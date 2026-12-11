#pragma once
#include <cstdint>
#include <string>
#include <vector>

/**
 * @file MatchRecords.h
 * @brief 戦績（R3a）：ランクサーバーの /api/matches と /api/matches/<番号> の JSON を、画面で使う形にする。
 *        成績の数が無い（版5までのゲームサーバーの試合）ときは -1
 */
namespace MatchRecords
{
    /// @brief 一覧の1行（自分から見た試合）
    struct Item
    {
        int64_t id = 0;
        int64_t endedAt = 0;          ///< 試合の終わり（UNIX ミリ秒）
        std::string mode;             ///< 1v1・2v2・ffa4
        std::string map;
        std::string result;           ///< win・lose・draw・void・none
        int team = 0;
        std::vector<int> teamRounds;  ///< チームごとの取ったラウンド
        int kills = -1, deaths = -1, damage = -1;
        bool replay = false;          ///< リプレイを落とせる
    };

    /// @brief 試合の表の1人
    struct Seat
    {
        int seat = 0, team = 0;
        std::string name;             ///< 表示名（ゲストは空）
        bool guest = false, bot = false, me = false;
        std::string outcome;          ///< played・dropped・out・kicked・left
        int kills = 0, deaths = 0;
        int damage = -1, assists = -1, firstKills = -1, hits = -1, fired = -1;
    };

    /// @brief 試合の表
    struct Detail
    {
        int64_t id = 0, startedAt = 0, endedAt = 0;
        std::string mode, map, end, result;
        int rounds = 0;
        std::vector<int> teamRounds;
        bool replay = false;
        int64_t replayBytes = 0;
        std::vector<Seat> seats;
    };

    /// @brief 一覧の JSON を読む。形が違えば false
    bool ParseList(const std::string& body, std::vector<Item>& out);
    /// @brief 試合の表の JSON を読む。形が違えば false
    bool ParseDetail(const std::string& body, Detail& out);

    /// @brief 1対1・2対2・4人戦
    const char* ModeLabel(const std::string& mode);
    /// @brief 勝ち・負け・引き分け・打ち切り・結果なし
    const char* ResultLabel(const std::string& result);
    /// @brief 自分のチームの得点と、いちばん多い相手の得点（「5 - 1」）
    std::string ScoreText(const std::vector<int>& teamRounds, int myTeam);
    /// @brief 「12/11 21:58」（この PC の時刻）
    std::string DateText(int64_t unixMs);
    /// @brief 試合の長さ（「2分15秒」）
    std::string LengthText(int64_t startedMs, int64_t endedMs);
}
