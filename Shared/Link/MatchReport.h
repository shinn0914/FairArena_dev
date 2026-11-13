#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include "Link/AdminMessages.h"

/**
 * @file MatchReport.h
 * @brief ゲームサーバーが管理ページへ送る、試合の報告（版2、M3）の小さな部品。
 *        ENet もシムも使わない計算だけをここに置き、自己試験（GameServerTests）で確かめる。
 */
namespace MatchReport
{
    /// @brief 0〜65535 に収めて丸める（負と NaN は 0）
    inline uint16_t Sat16(double v)
    {
        if (!(v > 0.0)) return 0;
        v = std::round(v);
        return v >= 65535.0 ? (uint16_t)65535 : (uint16_t)v;
    }

    /// @brief -32768〜32767 に収めて丸める（NaN は 0）
    inline int16_t SatS16(double v)
    {
        if (std::isnan(v)) return 0;
        v = std::round(v);
        if (v > 32767.0) return 32767;
        if (v < -32768.0) return -32768;
        return (int16_t)v;
    }

    /// @brief 0〜255 に収めて丸める（負と NaN は 0）
    inline uint8_t Sat8(double v)
    {
        if (!(v > 0.0)) return 0;
        v = std::round(v);
        return v >= 255.0 ? (uint8_t)255 : (uint8_t)v;
    }

    /// @brief 巻き戻しの量（tick）の区切り。1 tick ずつで、ADMIN_REWIND_BUCKETS − 1 以上は最後の区切り
    inline int RewindBucket(double backTicks)
    {
        if (!(backTicks > 0.0)) return 0;
        const double last = (double)(ADMIN_REWIND_BUCKETS - 1);
        return backTicks >= last ? ADMIN_REWIND_BUCKETS - 1 : (int)backTicks;
    }

    /// @brief 名前を固定長の欄に写す。ASCII の見える字だけを残し、入りきらなければ切る（余りは 0）
    template<size_t N>
    inline void CopyName(char(&dst)[N], const char* src)
    {
        size_t n = 0;
        for (size_t i = 0; src && src[i] != '\0' && n < N; ++i)
        {
            const unsigned char c = (unsigned char)src[i];
            if (c >= 0x20 && c < 0x7F) dst[n++] = (char)c;
        }
        for (; n < N; ++n) dst[n] = '\0';
    }

    /**
     * @struct SeatAccum
     * @brief 1人分の、毎秒の値の積み上げ。試合の要約の平均・最大・最小に使う。
     *        サーバーが測った値（RTT・上りのロス）は、つながっている秒だけ足す。
     *        クライアントの申告（下りのロス・揺れ・FPS）は、届いた秒だけ足す。
     */
    struct SeatAccum
    {
        uint32_t seconds = 0;
        double   rttSum = 0.0, rttMax = 0.0, upLossSum = 0.0;
        uint32_t statSeconds = 0;
        double   inLossSum = 0.0, jitterSum = 0.0, fpsSum = 0.0, fpsMin = 0.0;

        void AddSecond(double rttMs, double upLossPct)
        {
            ++seconds;
            rttSum += rttMs;
            if (rttMs > rttMax) rttMax = rttMs;
            upLossSum += upLossPct;
        }

        void AddClient(double inLossPct, double jitterMs, double fps)
        {
            if (statSeconds == 0 || fps < fpsMin) fpsMin = fps;
            ++statSeconds;
            inLossSum += inLossPct;
            jitterSum += jitterMs;
            fpsSum += fps;
        }

        /// @brief 要約の欄に入れる（値が無い欄は 0 のまま）
        void Fill(AdminSeatSummary& s) const
        {
            if (seconds > 0)
            {
                s.rttAvgMs = Sat16(rttSum / seconds);
                s.rttMaxMs = Sat16(rttMax);
                s.upLossAvg10 = Sat16(upLossSum / seconds * 10.0);
            }
            if (statSeconds > 0)
            {
                s.cInLossAvg10 = Sat16(inLossSum / statSeconds * 10.0);
                s.cJitterAvg10 = Sat16(jitterSum / statSeconds * 10.0);
                s.cFpsAvg10 = Sat16(fpsSum / statSeconds * 10.0);
                s.cFpsMin10 = Sat16(fpsMin * 10.0);
            }
            s.statSeconds = Sat16((double)statSeconds);
        }
    };
}
