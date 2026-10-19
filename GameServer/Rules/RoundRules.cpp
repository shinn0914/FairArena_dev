/**
 * @file RoundRules.cpp
 * @brief ラウンド制のルール。以前は GameSession の中にあったものを取り出した（S2c）。
 *        動きは変えていない（ログの文面も同じ）。
 */
#include "RoundRules.h"
#include <iostream>

/// @brief 席ごとの出現地点（x, z）。席0と1は今までの z=±15。
///        席2と3は仮の値で、モードごとの出現地点は step2 で決める
static const int SPAWN_XZ[MAX_PLAYERS][2] = { { 0, -15 }, { 0, 15 }, { -15, 0 }, { 15, 0 } };

std::unique_ptr<MatchRules> MakeRules(GameMode mode)
{
    // 今はどのモードもラウンド制。リスポーン制を足すときは、ここでモードごとに選ぶ
    return std::make_unique<RoundRules>(mode);
}

void RoundRules::SpawnPoint(int slot, int& x, int& z) const
{
    x = SPAWN_XZ[slot][0];
    z = SPAWN_XZ[slot][1];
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

    // 時間切れ。HP の多いチームの勝ち。同値は引き分けでスコアを増やさない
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

void RoundRules::OnGraceExpired(MatchContext& m)
{
    // 接続が残っているチームを数える。1つだけならそのチームの勝ち、
    // 1つも無ければ勝者を決めずに畳む（1対1では「残った側の勝ち／両者不在」）。
    // 2つ以上残る（3人以上の試合で一部だけ落ちた）ときの扱いは step2 で決める。
    // それまでは引き分けで畳む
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
    int hp[MAX_TEAMS] = {};
    for (int i = 0; i < m.PlayerCount(); ++i) hp[m.SlotTeam(i)] += m.Hp(i);

    int best = -1;
    bool tie = false;
    for (int t = 0; t < RuleOf(mode).teams; ++t)
    {
        if (best < 0 || hp[t] > hp[best]) { best = t; tie = false; }
        else if (hp[t] == hp[best]) tie = true;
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
