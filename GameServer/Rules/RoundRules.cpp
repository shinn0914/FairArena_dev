/**
 * @file RoundRules.cpp
 * @brief ラウンド制のルール。以前は GameSession の中にあったものを取り出した（S2c）。
 *        動きは変えていない（ログの文面も同じ）。
 */
#include "RoundRules.h"
#include <iostream>

std::unique_ptr<MatchRules> MakeRules(GameMode mode)
{
    // 今はどのモードもラウンド制。リスポーン制を足すときは、ここでモードごとに選ぶ
    return std::make_unique<RoundRules>(mode);
}

void RoundRules::TickInterval(MatchContext& m)
{
    if (++intervalTicks < INTERVAL_TICKS) return;

    // 合間が明けた。全員を出現地点へ戻して、次のラウンドを始める
    m.RespawnAll();
    roundTicks = ROUND_TICKS;
    inInterval = false;
    RoundStartPacket startPkt{};
    m.SendToAll(&startPkt, sizeof(startPkt));
}

bool RoundRules::TickRound(MatchContext& m)
{
    // ラウンド時間の消費。合間と切断の猶予の間は呼ばれないので、
    // 「シムが実際に進んだ tick」だけが減る。猶予でラウンド時間は溶けない
    if (--roundTicks > 0) return true;

    // 時間切れ。生き残りの多いチーム → HP の合計が多いチームの勝ち。並んだら引き分けでスコアを増やさない
    int w = TimeUpWinnerTeam(m);

    std::cout << "[GameSession] round time up. winner=" << w << " hp=";
    for (int i = 0; i < m.PlayerCount(); ++i)
        std::cout << (i ? "/" : "") << m.Hp(i);
    std::cout << "\n";

    EndRound(m, w);
    return false;   // この tick はシムを進めない
}

void RoundRules::OnKilled(MatchContext& m)
{
    // 生き残りが1チームだけになったら、そのチームがラウンドを取る。
    // 全員が倒れた（同じ tick に撃ち合った、step2b）なら引き分け。2チーム以上残っていれば続ける
    int last = -1;
    int teams = AliveTeams(m, last);
    if (teams == 1) EndRound(m, last);
    else if (teams == 0)
    {
        std::cout << "[GameSession] everyone went down in the same tick. draw\n";
        EndRound(m, -1);
    }
}

bool RoundRules::ShouldPause(const MatchContext& m) const
{
    // 止めて待つのは、戻ってくるかもしれない人（切断中で、自分で抜けていない・外れていない）がいるときだけ。
    // 自分で抜けた人は戻らないので待たない。その人は毎ラウンド倒れた扱いになり、試合は決着がつくまで続く（版7）
    bool present[MAX_TEAMS] = {};     // チームに、つながっている人がいる
    bool mayReturn[MAX_TEAMS] = {};   // チームに、戻ってくるかもしれない人がいる
    bool anyPresent = false, anyMayReturn = false;
    for (int i = 0; i < m.PlayerCount(); ++i)
    {
        const uint8_t t = m.SlotTeam(i);
        if (!m.IsDropped(i)) { present[t] = true; anyPresent = true; }
        else if (!m.IsLeft(i) && !m.IsOut(i)) { mayReturn[t] = true; anyMayReturn = true; }
    }
    // 2チーム制（1対1・2対2）：どちらかのチームが全員いなくなったら止める。相手がいないまま
    // 進めても試合にならないので、猶予を待つ。1対1は1人落ちれば止まる。2対2の1人だけなら止めない
    if (RuleOf(mode).teams == 2)
        return (!present[0] && mayReturn[0]) || (!present[1] && mayReturn[1]);
    // 4人戦：1人ずつ落ちても止めない（席は試合の終わりまで空けておく）。全員いなくなったときだけ止める。
    // これが無いと、誰もいないまま全員が倒れた扱いになり、引き分けのラウンドがいつまでも続く
    return !anyPresent && anyMayReturn;
}

void RoundRules::OnGraceExpired(MatchContext& m)
{
    // 接続が残っているチームを数える。1つだけならそのチームの勝ち、
    // 1つも無ければ勝者を決めずに畳む（「残った側の勝ち／両者不在」）。
    // 止めるのは2チーム制で片方が全員いないときだけなので、2つ以上残ることは無い
    bool seen[MAX_TEAMS] = {};
    int  aliveTeam = -1, aliveTeams = 0;
    for (int i = 0; i < m.PlayerCount(); ++i)
    {
        uint8_t t = m.SlotTeam(i);
        if (m.IsDropped(i) || seen[t]) continue;
        seen[t] = true;
        aliveTeam = t;
        ++aliveTeams;
    }

    if (aliveTeams == 0)
    {
        std::cout << "[GameSession] grace expired. everyone gone\n";
    }
    else
    {
        GameEndPacket gp{};
        gp.winnerTeam = (aliveTeams == 1) ? (uint8_t)aliveTeam : MATCH_DRAW;
        m.SendToPresent(&gp, sizeof(gp));
        std::cout << "[GameSession] grace expired. team" << (int)gp.winnerTeam << " wins\n";
    }

    // 残ったピアも明示的に切る。GameEnd が届かないと
    // クライアントが死んだ試合に留まり、次の試合に古い接続が混ざる
    m.CloseMatch();
}

void RoundRules::OnPlayerOut(MatchContext& m)
{
    // 外れていない人がいるチームを数える。1つだけなら、そのチームの勝ちで試合を終える
    // （4人戦の最後の1人）。1つも無ければ、結果を出さずに閉じる。2つ以上なら続ける
    bool seen[MAX_TEAMS] = {};
    int  lastTeam = -1, teams = 0;
    for (int i = 0; i < m.PlayerCount(); ++i)
    {
        if (m.IsOut(i)) continue;
        uint8_t t = m.SlotTeam(i);
        if (seen[t]) continue;
        seen[t] = true;
        lastTeam = t;
        ++teams;
    }
    if (teams >= 2) return;

    if (teams == 0)
    {
        std::cout << "[GameSession] everyone is out\n";
        m.CloseMatch();
        return;
    }
    GameEndPacket gp{};
    gp.winnerTeam = (uint8_t)lastTeam;
    std::cout << "[GameSession] only team" << lastTeam << " is left. match over\n";
    m.FinishMatch(gp);
}

void RoundRules::FillResume(ResumeSessionPacket& rp) const
{
    for (int t = 0; t < MAX_TEAMS; ++t) rp.teamRounds[t] = (uint8_t)teamRounds[t];
}

int RoundRules::AliveTeams(const MatchContext& m, int& lastTeam) const
{
    bool seen[MAX_TEAMS] = {};
    int  teams = 0;
    for (int i = 0; i < m.PlayerCount(); ++i)
    {
        if (!m.IsAlive(i)) continue;
        uint8_t t = m.SlotTeam(i);
        if (seen[t]) continue;
        seen[t] = true;
        lastTeam = t;
        ++teams;
    }
    return teams;
}

int RoundRules::TimeUpWinnerTeam(const MatchContext& m) const
{
    // 生き残りの人数 → 生き残りの HP の合計、の順に比べる。1対1は時間切れの時点で
    // 2人とも生きているので、今までどおり HP だけで決まる
    int alive[MAX_TEAMS] = {};
    int hp[MAX_TEAMS] = {};
    for (int i = 0; i < m.PlayerCount(); ++i)
    {
        if (!m.IsAlive(i)) continue;
        alive[m.SlotTeam(i)]++;
        hp[m.SlotTeam(i)] += m.Hp(i);
    }

    int best = -1;
    bool tie = false;
    for (int t = 0; t < RuleOf(mode).teams; ++t)
    {
        if (best >= 0 && alive[t] == alive[best] && hp[t] == hp[best]) { tie = true; continue; }
        if (best < 0 || alive[t] > alive[best] || (alive[t] == alive[best] && hp[t] > hp[best]))
        {
            best = t;
            tie = false;
        }
    }
    return tie ? -1 : best;
}

int RoundRules::LeadingTeam() const
{
    int best = -1;
    bool tie = false;
    for (int t = 0; t < RuleOf(mode).teams; ++t)
    {
        if (best < 0 || teamRounds[t] > teamRounds[best]) { best = t; tie = false; }
        else if (teamRounds[t] == teamRounds[best]) tie = true;
    }
    return tie ? -1 : best;
}

void RoundRules::EndRound(MatchContext& m, int winnerTeam)
{
    // 引き分けでもラウンドは消化したものとして数える。
    // これが無いと無効ラウンドが無限に続き、試合が終わらない
    roundsPlayed++;

    // winnerTeam < 0 は引き分け。どのチームのスコアも加算しない
    if (winnerTeam >= 0 && winnerTeam < MAX_TEAMS) teamRounds[winnerTeam]++;
    m.RoundEnded();   // 生き残り・試合にいた数を成績に数える（B2d-1）

    // ラウンド終了を全員へ通知。ヒット結果と同じ下りのキューに通す。直接送ると、
    // 遅延が掛かっている時にラウンド終了がキルのヒット結果を追い越し、
    // クライアントが HP を戻した後で「残り HP 0」が届いてしまう
    RoundEndPacket rp{};
    rp.roundWinnerTeam = (winnerTeam < 0) ? ROUND_DRAW : (uint8_t)winnerTeam;
    for (int t = 0; t < MAX_TEAMS; ++t) rp.teamRounds[t] = (uint8_t)teamRounds[t];
    rp.intervalMs = (uint16_t)(INTERVAL_TICKS * 1000 / 60);
    m.QueueToAll(&rp, sizeof(rp));

    // 先取到達、または消化ラウンド上限で試合終了
    const ModeRule& rule = RuleOf(mode);
    bool matchOver = (roundsPlayed >= rule.maxRounds);
    for (int t = 0; t < rule.teams; ++t)
        if (teamRounds[t] >= rule.roundsToWin) matchOver = true;

    if (!matchOver)
    {
        inInterval = true;
        intervalTicks = 0;
        return;
    }

    // 試合の勝者はラウンド勝者ではなくスコアから導出する。
    // 上限で終わる場合は誰も先取していないので、スコア比較でしか決まらない
    GameEndPacket gp{};
    int w = LeadingTeam();
    gp.winnerTeam = (w < 0) ? MATCH_DRAW : (uint8_t)w;

    std::cout << "[GameSession] match over. score=";
    for (int t = 0; t < rule.teams; ++t)
        std::cout << (t ? "-" : "") << teamRounds[t];
    std::cout << " played=" << roundsPlayed
        << " winner=" << (int)gp.winnerTeam << "\n";

    m.FinishMatch(gp);
}
