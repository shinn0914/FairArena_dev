#pragma once
#include "Link/AdminMessages.h"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <vector>

/**
 * @file MatchStore.h
 * @brief 今の試合を、メモリに持つ（管理と検知の段 M3）。
 *
 *        ゲームサーバーが試合ごとに毎秒送る様子（AdminMatchLive）の最新と、試合の始めからの1人ずつの推移を持つ。
 *        最新の様子は MAX_MATCHES 試合まで、推移は MAX_SERIES 試合まで（負荷試験で何百試合も立てても、メモリが増えすぎないように）。
 *        試合の要約（MatchSummary）が届いたら、その試合は終わったので外す。様子が STALE_MS 届かない試合
 *        （ゲームサーバーが落ちた・試合が消えた）も外す。終わった試合は DB の matches に残る（MatchDb.h）。
 *
 *        書くのは集める係（Collector）のスレッド、読むのは HTTP のスレッド。中は1つの鍵で守り、読む側には写しを返す。
 */

 /// @brief 推移の1点（1秒）。席ごとの毎秒の値をそのまま持つ
struct LivePoint
{
    int64_t t = 0;
    AdminSeatLive seat[ADMIN_SEATS]{};
};

/// @brief 今の試合1つ（写し）
struct LiveMatchInfo
{
    uint16_t port = 0;        ///< ゲームサーバーのポート
    bool     hasSeries = false;   ///< 推移を持っているか（推移は MAX_SERIES 試合まで）
    int64_t  lastMs = 0;      ///< 最後に様子が届いた時刻
    AdminMatchLive live{};    ///< 最新の様子
};

class MatchStore
{
public:
    /// @brief これだけ様子が届かなければ、その試合は消えたとみなして外す
    static constexpr int64_t STALE_MS = 10000;
    /// @brief 1試合の推移を持つ長さ（毎秒の点の数＝30分）
    static constexpr size_t MAX_POINTS = 1800;
    /// @brief 同時に持つ試合の数の上限（ゲームサーバー2台 × 定員 200。壊れたサーバーが違う ID を送り続けても増えすぎないように）
    static constexpr size_t MAX_MATCHES = 400;
    /// @brief 推移を持つ試合の数の上限（1試合の推移は 30分で約 230KB。超えた試合は最新の様子だけを持つ）
    static constexpr size_t MAX_SERIES = 64;

    // ---- 集める係から ----
    /// @brief 毎秒の様子。新しい試合なら足す（上限を超えたら足さずに false）
    bool OnLive(uint16_t port, const AdminMatchLive& m, int64_t now);
    /// @brief 試合の要約が届いた（その試合は終わった）。今の一覧から外す
    void OnSummary(uint64_t sessionId);
    /// @brief STALE_MS 様子が届かない試合を外す
    void Tick(int64_t now);

    // ---- HTTP から ----
    /// @brief 今の試合の一覧（始まった順）
    std::vector<LiveMatchInfo> List() const;
    /// @brief 今の試合1つと、その推移。無ければ false
    bool Detail(uint64_t sessionId, LiveMatchInfo& info, std::vector<LivePoint>& points) const;

private:
    struct Match
    {
        LiveMatchInfo info;
        std::deque<LivePoint> points;
    };

    mutable std::mutex mtx;
    std::map<uint64_t, Match> matches;   ///< セッション ID → 試合
};
