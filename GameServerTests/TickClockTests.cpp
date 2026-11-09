#include "Net/TickClock.h"
#include "TestCheck.h"
#include <cstdint>
#include <vector>

/**
 * @file TickClockTests.cpp
 * @brief 相手の表示で出す tick を決める TickClock（E）の自己試験。サーバーが 1/60 秒ごとに送った状態が、
 *        決めた遅れで届くとして、表示の tick の進み方・バッファ・速さの上限・合わせ直しを確かめる。
 */
namespace TickClockTest
{
    using Test::Result;
    using Test::Check;
    const double T = TickClock::TICK_MS;
    const double FRAME_MS = 1000.0 / 144.0;   ///< 144fps のフレーム

    /// @brief 決まった並びの乱数（試験の結果が毎回同じになるように）
    struct Lcg
    {
        uint32_t s = 12345;
        double Next() { s = s * 1664525u + 1013904223u; return (s >> 8) / 16777216.0; }   // 0〜1
    };

    /// @brief 流した結果
    struct Trace
    {
        double minStep = 1e9;    ///< 1フレームの表示の tick の進みの最小（慣らしの後）
        double maxStep = -1e9;   ///< 同じく最大
        int    ahead = 0;        ///< まだ届いていない tick を出そうとしたフレーム（止まる）の数
        int    frames = 0;
        double lastRender = 0.0;
        uint32_t newest = 0;     ///< 最後に届いた tick
    };

    /**
     * @brief tick を 1/60 秒ごとに送り、delay(番号) ms 遅れて届くとして（追い越しなし）、フレームごとに Advance する
     * @param warmupMs この時間までは数えない（バッファが決まるまで）
     */
    template <class Delay>
    Trace Simulate(TickClock& c, double startMs, double endMs, uint32_t firstTick, Delay delay, double warmupMs = 2500.0)
    {
        // 届く時刻を先に決める
        std::vector<double> arrive;
        double prev = 0.0;
        const int count = (int)((endMs - startMs) / T) + 1;
        for (int i = 0; i < count; ++i)
        {
            double a = startMs + i * T + delay(i);
            if (a < prev) a = prev;   // 前のものを追い越さない（送った順に届く）
            arrive.push_back(a);
            prev = a;
        }
        Trace r;
        size_t next = 0;
        double prevRender = 0.0;
        bool havePrev = false;
        for (double now = startMs; now < endMs; now += FRAME_MS)
        {
            // このフレームまでに届いたもの（ゲームではフレームの頭にまとめて受け取る）
            while (next < arrive.size() && arrive[next] <= now)
            {
                r.newest = firstTick + (uint32_t)next;
                c.OnArrival(r.newest, now);
                ++next;
            }
            const double render = c.Advance(now, FRAME_MS / 1000.0);
            if (now - startMs >= warmupMs && havePrev)
            {
                const double step = render - prevRender;
                if (step < r.minStep) r.minStep = step;
                if (step > r.maxStep) r.maxStep = step;
                if (render > (double)r.newest) ++r.ahead;
                ++r.frames;
            }
            prevRender = render;
            havePrev = true;
            r.lastRender = render;
        }
        return r;
    }

    void Run(Result& r)
    {
        const double expected = 60.0 * FRAME_MS / 1000.0;   // 1フレームの理想の進み（約 0.417 tick）

        // --- 届く前 ---
        {
            TickClock c;
            Check(r, c.Advance(1000.0, 0.007) == 0.0, "E: 何も届いていなければ 0 を返す（申告なし）");
            c.OnArrival(500, 1000.0);
            Check(r, std::fabs(c.Advance(1000.0, 0.007) - (500.0 - 1.0)) < 1e-6,
                "E: 始めたときは、届いた tick からバッファ（1 tick）の分だけ前に合わせる");
        }

        // --- 一定の遅れ（40ms）---
        {
            TickClock c;
            const Trace s = Simulate(c, 0.0, 6000.0, 1000, [](int) { return 40.0; });
            Check(r, c.BufferMs() >= TickClock::MIN_BUFFER_MS && c.BufferMs() <= 25.0,
                "E: 揺れが無ければ、バッファは 1 tick 近くまで短くなる");
            Check(r, s.minStep > expected * 0.94 && s.maxStep < expected * 1.06,
                "E: 揺れが無ければ、表示の tick は毎秒 60 ずつ一定に進む");
            Check(r, s.ahead == 0, "E: 揺れが無ければ、まだ届いていない tick を出さない（止まらない）");
        }

        // --- 揺れ（0〜30ms、追い越しなし）---
        {
            TickClock c;
            Lcg rnd;
            const Trace s = Simulate(c, 0.0, 10000.0, 1000, [&](int) { return 40.0 + 30.0 * rnd.Next(); });
            Check(r, c.BufferMs() >= 30.0 && c.BufferMs() <= 50.0,
                "E: 揺れが 30ms なら、バッファは遅れて届く分＋余裕（30〜50ms）");
            Check(r, s.minStep > expected * 0.94 && s.maxStep < expected * 1.06,
                "E: 揺れがあっても、表示の tick の進みは ±5% の中（届き方の揺れが動きの速さに出ない）");
            // バッファは遅れて届いた分の 98% の点までなので、残りと、まとめて遅れて届く分は1〜2フレーム止まる（戻るときはなじませる）
            Check(r, s.ahead <= s.frames / 20, "E: 揺れがあっても、止まるフレームは 5% 以下");
        }

        // --- 遅れが急に縮んだ（80ms → 30ms）：跳ばずに ±5% で追いつく ---
        {
            TickClock c;
            const Trace s = Simulate(c, 0.0, 9000.0, 1000, [](int i) { return i < 180 ? 80.0 : 30.0; });
            Check(r, s.maxStep < expected * 1.051 && s.minStep > expected * 0.949,
                "E: 見積もりが変わっても跳ばさず、進む速さは ±5% まで");
            Check(r, std::fabs(s.lastRender - ((double)s.newest - c.BufferMs() / T)) < 1.5,
                "E: 遅れが縮んだ後も、数秒で見積もりに追いつく");
        }

        // --- tick が大きく飛んだ（0.5 秒を超えるずれ）：合わせ直す ---
        {
            TickClock c;
            Simulate(c, 0.0, 3000.0, 1000, [](int) { return 40.0; });
            c.OnArrival(1000 + 180 + 600, 3010.0);   // 10 秒先の tick が届いた
            const double render = c.Advance(3010.0, FRAME_MS / 1000.0);
            Check(r, render > 1000.0 + 180.0 + 600.0 - 5.0, "E: 0.5 秒を超えてずれたら、ゆっくり追わずに合わせ直す");
        }

        // --- 揺れがひどい：バッファは上限まで ---
        {
            TickClock c;
            Simulate(c, 0.0, 6000.0, 1000, [](int i) { return (i % 20 == 0) ? 300.0 : 40.0; });
            Check(r, c.BufferMs() == TickClock::MAX_BUFFER_MS, "E: 揺れがひどくても、バッファは上限（100ms）まで");
        }

        // --- やり直し ---
        {
            TickClock c;
            Simulate(c, 0.0, 2000.0, 1000, [](int) { return 40.0; });
            c.Reset();
            Check(r, c.Advance(2000.0, 0.007) == 0.0 && c.BufferMs() == TickClock::MIN_BUFFER_MS,
                "E: Reset で何も届いていない状態に戻る（出現し直したとき）");
        }
    }
}

void RunTickClockTests(Test::Result& r) { TickClockTest::Run(r); }