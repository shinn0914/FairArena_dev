#pragma once
#include "MatchRules.h"

/**
 * @class RoundRules
 * @brief ラウンド制。最後に残ったチームがラウンドを取り、先取数に届くか、
 *        消化するラウンドの上限に届いたら試合終了（数はモードの規則 RuleOf から取る）。
 *        時間切れは、生き残りの人数 → HP の合計の順に比べ、ただ1つ多いチームの勝ち。並んだら引き分け。
 *        切断で止めるのは、2チーム制で片方のチームが全員いないときだけ（1対1 と同じ扱い）。
 */
class RoundRules : public MatchRules
{
public:
    explicit RoundRules(GameMode m) : mode(m) {}

    bool     InInterval() const override { return inInterval; }
    void     TickInterval(MatchContext& m) override;
    bool     TickRound(MatchContext& m) override;
    void     OnKilled(MatchContext& m) override;
    bool     ShouldPause(const MatchContext& m) const override;
    void     OnGraceExpired(MatchContext& m) override;
    void     OnPlayerOut(MatchContext& m) override;
    uint16_t RoundRemainTicks() const override { return (uint16_t)(roundTicks > 0 ? roundTicks : 0); }
    void     FillResume(ResumeSessionPacket& rp) const override;
    int      RoundsPlayed() const override { return roundsPlayed; }

private:
    static constexpr int ROUND_TICKS = 3600;     ///< 60Hz で60秒
    static constexpr int INTERVAL_TICKS = 180;   ///< 60Hz で3秒

    /// @brief 生き残っている人がいるチームの数。1つ以上なら lastTeam にその1つを入れる
    int  AliveTeams(const MatchContext& m, int& lastTeam) const;
    /// @brief 時間切れのときの勝ちチーム。生き残りの人数、次に生き残りの HP の合計が
    ///        ただ1つ最大のチーム。並んだら -1（引き分け）
    int  TimeUpWinnerTeam(const MatchContext& m) const;
    /// @brief 試合終了時の勝ちチーム。獲得ラウンドがただ1つ最大のチーム。並んだら -1
    int  LeadingTeam() const;
    /// @brief ラウンドを終える。winnerTeam < 0 は引き分け（得点なし）。
    ///        倒したときと、時間切れのときの両方から呼ぶ
    void EndRound(MatchContext& m, int winnerTeam);

    GameMode mode;
    int  teamRounds[MAX_TEAMS] = {};   ///< チームごとの獲得ラウンド数
    int  roundsPlayed = 0;             ///< 消化したラウンド数（引き分けも含む）
    int  roundTicks = ROUND_TICKS;     ///< ラウンドの残り tick
    bool inInterval = false;           ///< ラウンドの合間か
    int  intervalTicks = 0;            ///< 合間の経過。秒ではなく tick で数える
};
