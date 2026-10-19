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
            for (int i = 0; i < MAX_PLAYERS; ++i) { alive[i] = true; hp[i] = 100; dropped[i] = false; }
        }

        int     PlayerCount() const override { return count; }
        uint8_t SlotTeam(int slot) const override { return TeamOf(mode, (uint8_t)slot); }
        bool    IsAlive(int slot) const override { return alive[slot]; }
        int     Hp(int slot) const override { return hp[slot]; }
        bool    IsDropped(int slot) const override { return dropped[slot]; }

        void RespawnAll() override
        {
            ++respawns;
            for (int i = 0; i < MAX_PLAYERS; ++i) { alive[i] = true; hp[i] = 100; }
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

        // 試験が書き換える試合の様子
        bool alive[MAX_PLAYERS];
        int  hp[MAX_PLAYERS];
        bool dropped[MAX_PLAYERS];

        // ルールから届いたもの
        int  respawns = 0;       ///< RespawnAll の回数
        int  roundEnds = 0;      ///< RoundEnd の数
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
}
