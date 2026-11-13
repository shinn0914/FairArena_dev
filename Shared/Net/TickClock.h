#pragma once
#include <cstdint>
#include <cmath>
#include <deque>
#include <utility>
#include <vector>
#include <algorithm>

/**
 * @file TickClock.h
 * @brief 相手の表示（補間）で、いま何 tick 目を出すかを決める（E、設計書 9節）。
 *        サーバーは試合の状態を 1/60 秒ごとに送り、どれにも tick の番号が入っている。届き方は揺れるので、
 *        届いた時刻ではなく tick を時間の軸にする（届いた時刻を軸にすると、届き方の揺れがそのまま動きの速さのむらになる）。
 *        - 今のサーバーの tick：届いた中でいちばん早かったもの（1秒の窓）から見積もる（揺れで遅れたものに引っ張られない）
 *        - バッファ：いちばん早いものより遅れて届いた分の 98% の点 ＋ 8ms（2秒の窓）。遅れて届く分を待てる長さだけ取る。
 *          上限は 100ms（揺れのひどい回線でも、それより前の姿は出さない。隠れた後に撃たれる分の上限になる）
 *        - 表示する tick：毎秒 60 ずつ進め、見積もりとずれたら進む速さを ±5% まで変えて追いつく（跳ばさない）。
 *          0.5 秒を超えてずれたとき（始めたとき・長い途切れの後）だけ合わせ直す
 *        時刻は呼ぶ側が渡す（単体試験で時間を進められるように）。クライアントの RemotePlayer が使う。
 */
class TickClock
{
public:
    static constexpr double TICK_MS = 1000.0 / 60.0;
    static constexpr double OFFSET_WINDOW_MS = 1000.0;   ///< 今の tick の見積もりに使う窓
    static constexpr double LATE_WINDOW_MS = 2000.0;     ///< バッファを決める窓
    static constexpr double LATE_PERCENTILE = 0.98;      ///< 遅れて届いた分の、この点まで待つ
    static constexpr double MARGIN_MS = 8.0;             ///< バッファに足す余裕（届いた時刻はフレームの区切りでしか分からない分）
    static constexpr double MIN_BUFFER_MS = TICK_MS;     ///< 1 tick
    static constexpr double MAX_BUFFER_MS = 100.0;       ///< これより前の姿は出さない
    /// @brief バッファの上限を tick にしたもの。クライアントが申告する補間の遅れ（bufferTicks）の上限で、
    ///        サーバーの巻き戻しの上限にも使う。送るときにフレームの時間を足して丸めるので、1 tick 足してある（E part 2、版6）
    static constexpr uint32_t MAX_BUFFER_TICKS = (uint32_t)(MAX_BUFFER_MS / TICK_MS + 0.5) + 1;
    static constexpr double MAX_RATE_ADJUST = 0.05;      ///< 進む速さを変える幅（±5%）
    static constexpr double RATE_GAIN = 0.02;            ///< ずれ 1 tick あたりに変える速さ
    static constexpr double RESYNC_TICKS = 30.0;         ///< これより大きくずれたら合わせ直す（0.5 秒）

    /// @brief 何も届いていない状態に戻す（出現し直したとき）
    void Reset()
    {
        offsets.clear();
        lates.clear();
        started = false;
        renderTick = 0.0;
        bufferMs = MIN_BUFFER_MS;
    }

    /// @brief 試合の状態が届いた。tick はその状態のサーバーの tick
    void OnArrival(uint32_t tick, double nowMs)
    {
        const double off = tick * TICK_MS - nowMs;   // 大きいほど早く届いた
        offsets.push_back({ nowMs, off });
        while (offsets.size() > 1 && nowMs - offsets.front().first > OFFSET_WINDOW_MS) offsets.pop_front();
        lates.push_back({ nowMs, BestOffset() - off });
        while (lates.size() > 1 && nowMs - lates.front().first > LATE_WINDOW_MS) lates.pop_front();
    }

    /// @brief 毎フレーム呼ぶ。表示する tick（小数あり）を返す。まだ何も届いていなければ 0
    double Advance(double nowMs, double dtSec)
    {
        if (offsets.empty()) return 0.0;
        bufferMs = ComputeBuffer();
        const double target = (nowMs + BestOffset() - bufferMs) / TICK_MS;
        const double step = dtSec * 60.0;
        if (!started || std::fabs(target - renderTick) > RESYNC_TICKS)
        {
            renderTick = target;
            started = true;
        }
        else
        {
            // 次のフレームで見積もりからどれだけずれるかに合わせて、進む速さを少しだけ変える
            double adjust = (target - (renderTick + step)) * RATE_GAIN;
            if (adjust > MAX_RATE_ADJUST) adjust = MAX_RATE_ADJUST;
            if (adjust < -MAX_RATE_ADJUST) adjust = -MAX_RATE_ADJUST;
            renderTick += step * (1.0 + adjust);
        }
        return renderTick;
    }

    /// @brief 今のバッファ（ms）。いちばん早く届く場合より、どれだけ前の tick を出しているか
    double BufferMs() const { return bufferMs; }

private:
    double BestOffset() const
    {
        double best = -1e300;
        for (const auto& o : offsets) if (o.second > best) best = o.second;
        return best;
    }

    double ComputeBuffer() const
    {
        std::vector<double> l;
        l.reserve(lates.size());
        for (const auto& x : lates) l.push_back(x.second);
        const size_t k = (size_t)(LATE_PERCENTILE * (double)(l.size() - 1));
        std::nth_element(l.begin(), l.begin() + k, l.end());
        const double b = l[k] + MARGIN_MS;
        return b < MIN_BUFFER_MS ? MIN_BUFFER_MS : (b > MAX_BUFFER_MS ? MAX_BUFFER_MS : b);
    }

    std::deque<std::pair<double, double>> offsets;   ///< (届いた時刻, tick の時刻 − 届いた時刻)
    std::deque<std::pair<double, double>> lates;     ///< (届いた時刻, いちばん早いものより遅れた分)
    bool   started = false;
    double renderTick = 0.0;
    double bufferMs = MIN_BUFFER_MS;
};
