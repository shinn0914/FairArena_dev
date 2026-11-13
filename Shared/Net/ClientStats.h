#pragma once
#include <cmath>
#include <cstdint>
#include "Net/Packets.h"

/**
 * @file ClientStats.h
 * @brief ClientStatsPacket（版6）の詰め方と読み方。クライアントとボットが詰め、ゲームサーバーが読む。
 *        クライアントの申告なので、サーバーは読むときに範囲へ収める（管理ページに出すだけで、判定には使わない）。
 */

 /// @brief クライアントが送る間隔
static constexpr double CLIENT_STATS_INTERVAL_MS = 1000.0;

/// @brief サーバーが受ける最短の間隔。これより早く届いた分は捨てる（詰め込まれても数字が跳ねないように）
static constexpr double CLIENT_STATS_MIN_GAP_MS = 500.0;

/// @brief 読みやすい形の数字（小数は ms・%・回/秒）
struct ClientStatsValues
{
    float   rttMs = 0.0f;
    float   rttJitterMs = 0.0f;
    float   arrivalJitterMs = 0.0f;
    float   inLossPct = 0.0f;
    float   fps = 0.0f;
    float   tickRate = 0.0f;
    uint8_t flags = 0;
};

namespace ClientStatsDetail
{
    /// @brief 0.1 刻みの整数にする。負は 0、入りきらない分は上限
    inline uint16_t Tenths(double v)
    {
        if (!(v > 0.0)) return 0;   // 負と NaN
        const double t = std::round(v * 10.0);
        return t >= 65535.0 ? (uint16_t)65535 : (uint16_t)t;
    }
    /// @brief 上限で切る
    inline float Cap(float v, float hi) { return v > hi ? hi : v; }
}

/// @brief 送る形に詰める（クライアントとボット）
inline ClientStatsPacket PackClientStats(const ClientStatsValues& v)
{
    using namespace ClientStatsDetail;
    ClientStatsPacket p{};
    const double rtt = std::round((double)v.rttMs);
    p.rttMs = !(rtt > 0.0) ? (uint16_t)0 : (rtt >= 65535.0 ? (uint16_t)65535 : (uint16_t)rtt);
    p.rttJitter10 = Tenths(v.rttJitterMs);
    p.arrivalJitter10 = Tenths(v.arrivalJitterMs);
    p.inLoss10 = Tenths(v.inLossPct);
    p.fps10 = Tenths(v.fps);
    p.tickRate10 = Tenths(v.tickRate);
    p.flags = v.flags;
    return p;
}

/// @brief 届いた形から読む（ゲームサーバー）。どの値もありえる範囲へ収め、知らない印は落とす
inline ClientStatsValues UnpackClientStats(const ClientStatsPacket& p)
{
    using namespace ClientStatsDetail;
    ClientStatsValues v;
    v.rttMs = Cap((float)p.rttMs, 10000.0f);              // 10秒より長い往復は数字として意味が無い
    v.rttJitterMs = Cap(p.rttJitter10 / 10.0f, 5000.0f);
    v.arrivalJitterMs = Cap(p.arrivalJitter10 / 10.0f, 5000.0f);
    v.inLossPct = Cap(p.inLoss10 / 10.0f, 100.0f);
    v.fps = Cap(p.fps10 / 10.0f, 1000.0f);
    v.tickRate = Cap(p.tickRate10 / 10.0f, 1000.0f);
    v.flags = (uint8_t)(p.flags & (CLIENT_STATS_BOT | CLIENT_STATS_RELAY));
    return v;
}
