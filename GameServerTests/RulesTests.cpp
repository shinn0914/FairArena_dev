#include <cstring>
#include "Rules/MatchRules.h"
#include "TestCheck.h"

/**
 * @file RulesTests.cpp
 * @brief ルールの自己試験（step2a で作り、step2b で GameServerTests へ移した）。
 *
 *        ルールは MatchContext を通してしか試合に触らないので、偽物の試合（FakeMatch）を
 *        渡せば、ENet もシムも動かさずに「誰が倒れたら・時間が切れたら・切断したら
 *        どうなるか」を確かめられる。MakeRules で、サーバーが実際に使うルールを試す。
 *        通らなかった項目だけを NG として出し、最後に数をまとめて出す。
 */
namespace RulesTest
{
    /**
     * @class FakeMatch
     * @brief ルールから見た偽物の試合。生死と HP は試験が直接書き換え、
     *        ルールから送られたものと呼ばれた回数を数えるだけ。
     */
    class FakeMatch final : public MatchContext
    {
    public:
        explicit FakeMatch(GameMode m) : mode(m), count(RuleOf(m).players)
        {
            for (int i = 0; i < MAX_PLAYERS; ++i) { alive[i] = true; hp[i] = 100; dropped[i] = false; out[i] = false; left[i] = false; }
        }

        int     PlayerCount() const override { return count; }
        uint8_t SlotTeam(int slot) const override { return TeamOf(mode, (uint8_t)slot); }
        bool    IsAlive(int slot) const override { return alive[slot]; }
        int     Hp(int slot) const override { return hp[slot]; }
        bool    IsDropped(int slot) const override { return dropped[slot]; }
        bool    IsOut(int slot) const override { return out[slot]; }
        bool    IsLeft(int slot) const override { return left[slot]; }

        void RespawnAll() override
        {
            ++respawns;
            // 試合と同じく、外れた人は出現しない
            for (int i = 0; i < MAX_PLAYERS; ++i) { alive[i] = !out[i]; hp[i] = out[i] ? 0 : 100; }
        }
        void QueueToAll(const void* data, size_t size) override { Record(data, size); }
        void SendToAll(const void* data, size_t size) override { Record(data, size); }
        void SendToPresent(const void* data, size_t size) override { ++presentSends; Record(data, size); }
        void FinishMatch(const GameEndPacket& result) override
        {
            Record(&result, sizeof(result));
            finished = true;
            closed = true;
        }
        void CloseMatch() override { closed = true; }
        void RoundEnded() override { ++roundEndedCalls; }

        // 試験が書き換える試合の様子
        bool alive[MAX_PLAYERS];
        int  hp[MAX_PLAYERS];
        bool dropped[MAX_PLAYERS];
        bool out[MAX_PLAYERS];
        bool left[MAX_PLAYERS];

        // ルールから届いたもの
        int  respawns = 0;       ///< RespawnAll の回数
        int  roundEnds = 0;      ///< RoundEnd の数
        int  roundEndedCalls = 0;   ///< RoundEnded の回数（成績を数える合図、B2d-1）
        int  roundStarts = 0;    ///< RoundStart の数
        int  gameEnds = 0;       ///< GameEnd の数（FinishMatch も含む）
        int  presentSends = 0;   ///< SendToPresent の回数
        bool finished = false;   ///< FinishMatch が呼ばれた
        bool closed = false;     ///< 試合が閉じられた（FinishMatch か CloseMatch）
        RoundEndPacket lastRoundEnd{};
        GameEndPacket  lastGameEnd{};

    private:
        /// @brief 送られたパケットを種類で数え、最後の1つを取っておく
        void Record(const void* data, size_t size)
        {
            PacketType t{};
            std::memcpy(&t, data, sizeof(t));
            if (t == PacketType::RoundEnd && size == sizeof(RoundEndPacket))
            {
                ++roundEnds;
                std::memcpy(&lastRoundEnd, data, size);
            }
            else if (t == PacketType::RoundStart) ++roundStarts;
            else if (t == PacketType::GameEnd && size == sizeof(GameEndPacket))
            {
                ++gameEnds;
                std::memcpy(&lastGameEnd, data, size);
            }
        }

        GameMode mode;
        int      count;
    };

    using Test::Result;
    using Test::Check;

    /// @brief 席を倒して、ルールへ知らせる（試合では射撃の処理から呼ばれる）
    inline void Kill(FakeMatch& m, MatchRules& rules, int slot)
    {
        m.alive[slot] = false;
        m.hp[slot] = 0;
        rules.OnKilled(m);
    }

    /// @brief ラウンドの合間を最後まで進める。明ければ true
    inline bool FinishInterval(FakeMatch& m, MatchRules& rules)
    {
        for (int i = 0; i < 100000 && rules.InInterval(); ++i) rules.TickInterval(m);
        return !rules.InInterval();
    }

    /// @brief 時間切れまでラウンドを進める。時間切れ（シムを止めた tick）まで何 tick かかったかを返す
    inline int RunToTimeUp(FakeMatch& m, MatchRules& rules)
    {
        int n = 0;
        while (n < 100000)
        {
            ++n;
            if (!rules.TickRound(m)) break;
        }
        return n;
    }

    /// @brief 倒したらラウンドが終わり、合間が明けると全員が戻って次のラウンドが始まる
    inline void TestDuelKill(Result& r)
    {
        FakeMatch m(GameMode::Duel);
        auto rules = MakeRules(GameMode::Duel);

        Kill(m, *rules, 1);
        Check(r, m.roundEnds == 1 && m.lastRoundEnd.roundWinnerTeam == 0, "duel: 席1を倒すとチーム0がラウンドを取る");
        Check(r, m.roundEndedCalls == 1, "duel: ラウンドが終わると、成績を数える合図が1回届く");
        Check(r, rules->InInterval(), "duel: ラウンドの後は合間になる");
        Check(r, FinishInterval(m, *rules) && m.respawns == 1 && m.roundStarts == 1,
            "duel: 合間が明けると全員が戻り、次のラウンドが始まる");
        Check(r, rules->RoundRemainTicks() == 60 * 60, "duel: 次のラウンドは60秒");

        Kill(m, *rules, 0);
        Check(r, m.lastRoundEnd.roundWinnerTeam == 1, "duel: 席0を倒すとチーム1がラウンドを取る");
        Check(r, m.lastRoundEnd.teamRounds[0] == 1 && m.lastRoundEnd.teamRounds[1] == 1, "duel: 得点は 1-1");
        Check(r, !m.finished, "duel: 2ラウンドでは試合は終わらない");
    }

    /// @brief 先取数に届いたら試合が終わり、勝ったチームが送られる
    inline void TestDuelFirstToWin(Result& r)
    {
        FakeMatch m(GameMode::Duel);
        auto rules = MakeRules(GameMode::Duel);
        const int need = RuleOf(GameMode::Duel).roundsToWin;

        for (int k = 0; k < need - 1; ++k)
        {
            Kill(m, *rules, 1);
            FinishInterval(m, *rules);
        }
        Check(r, !m.finished, "duel: 先取数の1つ手前では試合は終わらない");
        Kill(m, *rules, 1);
        Check(r, m.finished && m.gameEnds == 1 && m.lastGameEnd.winnerTeam == 0, "duel: 先取数に届いたチーム0の勝ち");
        Check(r, m.roundEndedCalls == m.roundEnds, "duel: 試合が終わる最後のラウンドも、成績を数える合図が届く");
        Check(r, !rules->InInterval(), "duel: 試合が終わったら合間に入らない");
    }

    /// @brief 時間切れは HP の多いチームがラウンドを取る。並んだら引き分けで、得点は増えない
    inline void TestDuelTimeUp(Result& r)
    {
        FakeMatch m(GameMode::Duel);
        auto rules = MakeRules(GameMode::Duel);

        m.hp[0] = 80;
        m.hp[1] = 50;
        Check(r, RunToTimeUp(m, *rules) == 60 * 60, "duel: 60秒で時間切れになる");
        Check(r, m.roundEnds == 1 && m.lastRoundEnd.roundWinnerTeam == 0, "duel: 時間切れは HP の多いチーム0の勝ち");

        FinishInterval(m, *rules);   // 戻ると HP は 100 ずつで並ぶ
        RunToTimeUp(m, *rules);
        Check(r, m.roundEnds == 2 && m.lastRoundEnd.roundWinnerTeam == ROUND_DRAW, "duel: HP が並んだら引き分け");
        Check(r, m.lastRoundEnd.teamRounds[0] == 1 && m.lastRoundEnd.teamRounds[1] == 0, "duel: 引き分けでは得点が増えない");
    }

    /// @brief 引き分けが続いても、ラウンドの上限で試合が終わる（得点が並べば引き分け）
    inline void TestDuelRoundCap(Result& r)
    {
        FakeMatch m(GameMode::Duel);
        auto rules = MakeRules(GameMode::Duel);
        const int cap = RuleOf(GameMode::Duel).maxRounds;

        for (int k = 0; k < cap && !m.finished; ++k)
        {
            RunToTimeUp(m, *rules);
            if (!m.finished) FinishInterval(m, *rules);
        }
        Check(r, m.finished && m.roundEnds == cap, "duel: ラウンドの上限で試合が終わる");
        Check(r, m.lastGameEnd.winnerTeam == MATCH_DRAW, "duel: 得点が並んだまま上限に届いたら引き分け");
    }

    /// @brief 切断の猶予が切れたら、残っている側の勝ちで試合を閉じる。誰も残っていなければ結果は送らない
    inline void TestDuelGrace(Result& r)
    {
        {
            FakeMatch m(GameMode::Duel);
            auto rules = MakeRules(GameMode::Duel);
            m.dropped[1] = true;
            rules->OnGraceExpired(m);
            Check(r, m.presentSends == 1 && m.lastGameEnd.winnerTeam == 0 && m.closed, "duel: 猶予切れは残った席0の勝ち");
        }
        {
            FakeMatch m(GameMode::Duel);
            auto rules = MakeRules(GameMode::Duel);
            m.dropped[0] = m.dropped[1] = true;
            rules->OnGraceExpired(m);
            Check(r, m.gameEnds == 0 && m.closed, "duel: 両方いなければ結果を送らずに閉じる");
        }
    }

    /// @brief 同じ tick に両方が倒れたら（相討ち）、そのラウンドは引き分けで、得点は増えない（step2b）
    inline void TestDuelTrade(Result& r)
    {
        FakeMatch m(GameMode::Duel);
        auto rules = MakeRules(GameMode::Duel);

        // 試合は、その tick に倒れた人をまとめて倒してから、ルールへ1回だけ知らせる
        m.alive[0] = m.alive[1] = false;
        m.hp[0] = m.hp[1] = 0;
        rules->OnKilled(m);
        Check(r, m.roundEnds == 1 && m.lastRoundEnd.roundWinnerTeam == ROUND_DRAW, "duel: 相討ちは引き分け");
        Check(r, m.lastRoundEnd.teamRounds[0] == 0 && m.lastRoundEnd.teamRounds[1] == 0, "duel: 相討ちでは得点が増えない");
        Check(r, rules->InInterval() && !m.finished, "duel: 相討ちの後は合間になり、試合は続く");
    }

    /// @brief 2対2：1人倒れただけでは続き、相手チームが2人とも倒れたらラウンドを取る（step2c）
    inline void TestTeamRound(Result& r)
    {
        FakeMatch m(GameMode::Team);
        auto rules = MakeRules(GameMode::Team);

        Kill(m, *rules, 1);   // チーム1（席1と3）の1人
        Check(r, m.roundEnds == 0, "team: 1人倒れただけではラウンドは続く");
        Kill(m, *rules, 3);
        Check(r, m.roundEnds == 1 && m.lastRoundEnd.roundWinnerTeam == 0, "team: 相手チームが2人とも倒れたらチーム0がラウンドを取る");
    }

    /// @brief 時間切れは、生き残りの人数 → 生き残りの HP の合計 → 引き分け（step2c）
    inline void TestTeamTimeUp(Result& r)
    {
        {
            FakeMatch m(GameMode::Team);
            auto rules = MakeRules(GameMode::Team);
            m.hp[0] = 10; m.hp[2] = 10;          // チーム0は2人とも生きているが、HP が少ない
            m.alive[3] = false; m.hp[3] = 0;     // チーム1は1人だけ
            RunToTimeUp(m, *rules);
            Check(r, m.lastRoundEnd.roundWinnerTeam == 0, "team: 時間切れは、HP が少なくても生き残りの多いチームの勝ち");
        }
        {
            FakeMatch m(GameMode::Team);
            auto rules = MakeRules(GameMode::Team);
            m.hp[0] = 50;                         // 2人ずつ生きていて、チーム0の HP の合計が少ない
            RunToTimeUp(m, *rules);
            Check(r, m.lastRoundEnd.roundWinnerTeam == 1, "team: 生き残りが同じなら、HP の合計が多いチームの勝ち");
        }
        {
            FakeMatch m(GameMode::Team);
            auto rules = MakeRules(GameMode::Team);
            RunToTimeUp(m, *rules);
            Check(r, m.lastRoundEnd.roundWinnerTeam == ROUND_DRAW, "team: 人数も HP も並んだら引き分け");
        }
    }

    /// @brief 4人戦：最後に残った1人がラウンドを取り、先取数に届いたら試合が終わる（step2c）
    inline void TestFfaRounds(Result& r)
    {
        FakeMatch m(GameMode::FreeForAll);
        auto rules = MakeRules(GameMode::FreeForAll);

        Kill(m, *rules, 0);
        Kill(m, *rules, 1);
        Check(r, m.roundEnds == 0, "ffa: 2人残っていればラウンドは続く");
        Kill(m, *rules, 2);
        Check(r, m.roundEnds == 1 && m.lastRoundEnd.roundWinnerTeam == 3, "ffa: 最後に残った席3がラウンドを取る");

        const int need = RuleOf(GameMode::FreeForAll).roundsToWin;
        for (int k = 1; k < need; ++k)
        {
            FinishInterval(m, *rules);
            Kill(m, *rules, 0);
            Kill(m, *rules, 1);
            Kill(m, *rules, 2);
        }
        Check(r, m.finished && m.lastGameEnd.winnerTeam == 3, "ffa: 先取数に届いた席3の勝ち");
    }

    /// @brief 4人戦の時間切れは、生き残りの中で HP の多い人の勝ち（step2c）
    inline void TestFfaTimeUp(Result& r)
    {
        FakeMatch m(GameMode::FreeForAll);
        auto rules = MakeRules(GameMode::FreeForAll);
        m.alive[0] = false; m.hp[0] = 0;
        m.hp[1] = 40; m.hp[2] = 90; m.hp[3] = 60;
        RunToTimeUp(m, *rules);
        Check(r, m.lastRoundEnd.roundWinnerTeam == 2, "ffa: 時間切れは、生き残りの中で HP の多い席2の勝ち");
    }

    /// @brief 切断で止めるのは、2チーム制で片方のチームが全員いないときだけ（step2c）
    inline void TestPauseRule(Result& r)
    {
        {
            FakeMatch m(GameMode::Duel);
            auto rules = MakeRules(GameMode::Duel);
            m.dropped[1] = true;
            Check(r, rules->ShouldPause(m), "pause: 1対1 は1人落ちれば止める（今までと同じ）");
        }
        {
            FakeMatch m(GameMode::Team);
            auto rules = MakeRules(GameMode::Team);
            m.dropped[1] = true;
            Check(r, !rules->ShouldPause(m), "pause: 2対2 で1人落ちただけなら止めない");
            m.dropped[3] = true;
            Check(r, rules->ShouldPause(m), "pause: 2対2 で片方のチームが2人とも落ちたら止める");
            m.dropped[3] = false;
            m.dropped[2] = true;
            Check(r, !rules->ShouldPause(m), "pause: 両チームから1人ずつ落ちても止めない");
        }
        {
            FakeMatch m(GameMode::FreeForAll);
            auto rules = MakeRules(GameMode::FreeForAll);
            m.dropped[0] = m.dropped[1] = m.dropped[2] = true;
            Check(r, !rules->ShouldPause(m), "pause: 4人戦は1人でも残っていれば止めない");
            m.dropped[3] = true;
            Check(r, rules->ShouldPause(m), "pause: 4人戦で全員いなくなったら止める（版7）");
            m.left[0] = m.left[1] = m.left[2] = m.left[3] = true;
            Check(r, !rules->ShouldPause(m), "pause: 4人戦で全員が自分で抜けたら止めない（戻ってくる人がいない）");
        }
    }

    /// @brief 自分で抜けた人のためには止めない（版7）。抜けた人は戻らないので、試合は決着がつくまで続ける
    inline void TestLeftPause(Result& r)
    {
        {
            FakeMatch m(GameMode::Duel);
            auto rules = MakeRules(GameMode::Duel);
            m.dropped[1] = true;
            m.left[1] = true;
            Check(r, !rules->ShouldPause(m), "left: 1対1 で相手が抜けたら止めずに続ける");
            m.dropped[0] = true;
            Check(r, rules->ShouldPause(m), "left: 抜けた相手の残った方も落ちたら、戻ってくるのを待って止める");
        }
        {
            FakeMatch m(GameMode::Team);
            auto rules = MakeRules(GameMode::Team);
            m.dropped[1] = m.dropped[3] = true;
            m.left[1] = true;
            Check(r, rules->ShouldPause(m), "left: 2対2 で1人が抜け、もう1人が落ちたら、戻るのを待って止める");
            m.left[3] = true;
            Check(r, !rules->ShouldPause(m), "left: 2対2 で片方のチームが2人とも抜けたら止めずに続ける");
        }
        {
            // 抜けた人は出現するが、いないので倒れる。残ったチームがラウンドを取り、先取数で決着する
            FakeMatch m(GameMode::Team);
            auto rules = MakeRules(GameMode::Team);
            m.dropped[1] = m.dropped[3] = true;
            m.left[1] = m.left[3] = true;
            const int toWin = RuleOf(GameMode::Team).roundsToWin;
            for (int k = 0; k < toWin && !m.finished; ++k)
            {
                Kill(m, *rules, 1);
                Kill(m, *rules, 3);
                if (!m.finished) FinishInterval(m, *rules);
            }
            Check(r, m.finished && m.lastGameEnd.winnerTeam == 0, "left: 抜けたチームは毎ラウンド倒れ、残ったチーム0が先取数で勝つ");
        }
    }

    /// @brief 2対2 で止めている間に猶予が切れたら、いないチームの負け（step2c）
    inline void TestTeamGraceExpired(Result& r)
    {
        FakeMatch m(GameMode::Team);
        auto rules = MakeRules(GameMode::Team);
        m.dropped[0] = m.dropped[2] = true;
        rules->OnGraceExpired(m);
        Check(r, m.lastGameEnd.winnerTeam == 1 && m.closed, "team: 止めている間に猶予が切れたら、残ったチーム1の勝ち");
    }

    /// @brief 止めないときに、猶予が切れて外れた人が出た（step2c）
    inline void TestPlayerOut(Result& r)
    {
        {
            FakeMatch m(GameMode::Team);
            auto rules = MakeRules(GameMode::Team);
            m.dropped[1] = m.out[1] = true;
            rules->OnPlayerOut(m);
            Check(r, !m.finished && !m.closed, "out: 2対2 で1人外れても、2対1 で続く");
        }
        {
            FakeMatch m(GameMode::FreeForAll);
            auto rules = MakeRules(GameMode::FreeForAll);
            m.dropped[0] = m.out[0] = true;
            m.dropped[2] = m.out[2] = true;
            rules->OnPlayerOut(m);
            Check(r, !m.finished, "out: 4人戦で2人残っていれば続く");
            m.dropped[3] = m.out[3] = true;
            rules->OnPlayerOut(m);
            Check(r, m.finished && m.lastGameEnd.winnerTeam == 1, "out: 4人戦で最後に残った席1の勝ち");
        }
        {
            FakeMatch m(GameMode::FreeForAll);
            auto rules = MakeRules(GameMode::FreeForAll);
            for (int i = 0; i < MAX_PLAYERS; ++i) m.dropped[i] = m.out[i] = true;
            rules->OnPlayerOut(m);
            Check(r, m.closed && m.gameEnds == 0, "out: 全員外れたら結果を送らずに閉じる");
        }
    }
}

/// @brief ルールの自己試験を全部走らせる
void RunRulesTests(Test::Result& r)
{
    RulesTest::TestDuelKill(r);
    RulesTest::TestDuelFirstToWin(r);
    RulesTest::TestDuelTimeUp(r);
    RulesTest::TestDuelRoundCap(r);
    RulesTest::TestDuelGrace(r);
    RulesTest::TestDuelTrade(r);
    RulesTest::TestTeamRound(r);
    RulesTest::TestTeamTimeUp(r);
    RulesTest::TestFfaRounds(r);
    RulesTest::TestFfaTimeUp(r);
    RulesTest::TestPauseRule(r);
    RulesTest::TestLeftPause(r);
    RulesTest::TestTeamGraceExpired(r);
    RulesTest::TestPlayerOut(r);
}
