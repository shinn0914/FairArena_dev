#include "Net/ClientStats.h"
#include "Net/TickClock.h"
#include "Fps/ShotJudge.h"
#include "TestCheck.h"
#include <cmath>
#include <limits>

/**
 * @file ClientStatsTests.cpp
 * @brief 版6で足したものの自己試験：ClientStats の詰め方と読み方（読むときに範囲へ収めるか）、
 *        クライアントとサーバーが同じバッファの上限を使っているか。
 */
namespace ClientStatsTest
{
    using Test::Result;
    using Test::Check;

    bool Near(float a, float b) { return std::fabs(a - b) < 0.051f; }

    /// @brief ふつうの値は、0.1 刻みに丸められて同じ値に戻る
    void RoundTrip(Result& r)
    {
        ClientStatsValues v;
        v.rttMs = 42.4f;
        v.rttJitterMs = 3.26f;
        v.arrivalJitterMs = 1.04f;
        v.inLossPct = 2.5f;
        v.fps = 143.97f;
        v.tickRate = 59.9f;
        v.flags = CLIENT_STATS_RELAY;
        const ClientStatsPacket p = PackClientStats(v);
        Check(r, p.type == PacketType::ClientStats, "ClientStats: 種類が ClientStats");
        Check(r, p.rttMs == 42, "ClientStats: RTT は ms に丸める");
        Check(r, p.rttJitter10 == 33 && p.inLoss10 == 25 && p.fps10 == 1440, "ClientStats: 小数は 0.1 刻みに丸める");

        const ClientStatsValues u = UnpackClientStats(p);
        Check(r, Near(u.rttMs, 42.0f) && Near(u.rttJitterMs, 3.3f) && Near(u.arrivalJitterMs, 1.0f),
            "ClientStats: RTT と揺れが戻る");
        Check(r, Near(u.inLossPct, 2.5f) && Near(u.fps, 144.0f) && Near(u.tickRate, 59.9f),
            "ClientStats: ロス・FPS・Tick Rate が戻る");
        Check(r, u.flags == CLIENT_STATS_RELAY, "ClientStats: 中継の印が戻る");
    }

    /// @brief 詰めるとき：負・NaN は 0、入りきらない値は上限（送る側で壊れた値を作らない）
    void PackLimits(Result& r)
    {
        ClientStatsValues v;
        v.rttMs = -5.0f;
        v.rttJitterMs = std::numeric_limits<float>::quiet_NaN();
        v.inLossPct = -1.0f;
        v.fps = 1.0e9f;
        v.tickRate = 70000.0f;
        const ClientStatsPacket p = PackClientStats(v);
        Check(r, p.rttMs == 0 && p.rttJitter10 == 0 && p.inLoss10 == 0, "ClientStats: 負と NaN は 0 で詰める");
        Check(r, p.fps10 == 65535 && p.tickRate10 == 65535, "ClientStats: 入りきらない値は上限で詰める");
    }

    /// @brief 読むとき：クライアントの申告なので、ありえない値は範囲へ収め、知らない印は落とす
    void UnpackLimits(Result& r)
    {
        ClientStatsPacket p{};
        p.rttMs = 60000;
        p.rttJitter10 = 65535;
        p.arrivalJitter10 = 65535;
        p.inLoss10 = 2000;       // 200%
        p.fps10 = 65535;
        p.tickRate10 = 65535;
        p.flags = 0xFF;
        const ClientStatsValues u = UnpackClientStats(p);
        Check(r, u.rttMs == 10000.0f, "ClientStats: RTT は 10 秒で切る");
        Check(r, u.rttJitterMs == 5000.0f && u.arrivalJitterMs == 5000.0f, "ClientStats: 揺れは 5 秒で切る");
        Check(r, u.inLossPct == 100.0f, "ClientStats: ロスは 100% で切る");
        Check(r, u.fps == 1000.0f && u.tickRate == 1000.0f, "ClientStats: FPS と Tick Rate は 1000 で切る");
        Check(r, u.flags == (CLIENT_STATS_BOT | CLIENT_STATS_RELAY), "ClientStats: 知らない印は落とす");
    }

    /// @brief バッファの上限：クライアント（TickClock）とサーバー（ShotJudge）が同じ値で、100ms を覆う
    void BufferCap(Result& r)
    {
        Check(r, TickClock::MAX_BUFFER_TICKS == 7, "版6: 申告するバッファの上限は 7 tick");
        Check(r, MAX_VIEW_BUFFER_TICKS == TickClock::MAX_BUFFER_TICKS, "版6: サーバーの巻き戻しの上限とクライアントの上限が同じ");
        Check(r, TickClock::MAX_BUFFER_TICKS * TickClock::TICK_MS >= TickClock::MAX_BUFFER_MS,
            "版6: 上限の tick がバッファの上限（100ms）を覆う");
    }
}

void RunClientStatsTests(Test::Result& r)
{
    using namespace ClientStatsTest;
    RoundTrip(r);
    PackLimits(r);
    UnpackLimits(r);
    BufferCap(r);
}