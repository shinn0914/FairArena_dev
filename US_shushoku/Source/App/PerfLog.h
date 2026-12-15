#pragma once
#include "App/Debug.h"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>

/**
 * @file PerfLog.h
 * @brief 重さを測る。見た目や機能を足す前と後で、同じ場面の数字を比べるために使う。
 *        読み込みの時間は、いつも Debug::Log に出す（起動と試合の始まりだけなので軽い）。
 *        フレームの時間は、--perf=<ファイル> を付けたときだけ、1秒ごとに1行出す（ファイルにも書く）
 */
namespace PerfLog
{
    namespace detail
    {
        inline std::string path;            ///< --perf= で渡されたファイル。空ならフレームの時間は出さない
        inline double lastFrameMs = 0.0;    ///< 前のフレームを数えた時刻
        inline double windowStartMs = 0.0;  ///< 今の1秒を数え始めた時刻
        inline int    frames = 0;           ///< 今の1秒に数えたフレームの数
        inline double sum[4] = {};          ///< 合計。順に フレームの間隔・更新・描画・表示の待ち
        inline double peak[4] = {};         ///< 最大。順番は sum と同じ
    }

    /// @brief 今の時刻（ミリ秒）。2つの差を取って使う
    inline double NowMs()
    {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    }

    /// @brief 1行出す。--perf= があれば、そのファイルの終わりにも足す
    inline void Line(const std::string& text)
    {
        Debug::Log(text);
        if (detail::path.empty()) return;
        std::ofstream file(detail::path, std::ios::app);
        file << text << "\n";
    }

    /// @brief フレームの時間を出すようにする（--perf=<ファイル>）
    inline void Enable(const std::string& file)
    {
        detail::path = file;
        Line("[Perf] ---- start ----");
    }

    /// @brief 掛かった時間を「[Perf] 名前 12.3 ms」と出す（読み込みの時間）
    inline void Took(const char* name, double ms)
    {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "[Perf] %s %.1f ms", name, ms);
        Line(buf);
    }

    /// @brief 作ってから壊れるまでの時間を出す。関数の初めに置くと、その関数の合計になる
    class Scope
    {
    public:
        explicit Scope(const char* scopeName) : name(scopeName), start(NowMs()) {}
        ~Scope() { Took(name, NowMs() - start); }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    private:
        const char* name;
        double start;
    };

    /**
     * @brief 1フレームぶんを足す。1秒たつごとに、平均と最大を1行出す。
     *        垂直同期があると、フレームの間隔は画面の速さ（60Hz なら 16.67ms）で止まる。
     *        余裕を見るときは update と draw を見るか、--novsync を付けて frame を見る
     * @param updateMs  更新（通信・シム・画面の切り替え）に掛かった時間
     * @param drawMs    描画の命令を出すのに掛かった時間（表示の待ちは除く）
     * @param presentMs 表示（Present）で待った時間
     */
    inline void AddFrame(double updateMs, double drawMs, double presentMs)
    {
        using namespace detail;
        if (path.empty()) return;

        const double now = NowMs();
        if (lastFrameMs == 0.0) { lastFrameMs = windowStartMs = now; return; }

        const double value[4] = { now - lastFrameMs, updateMs, drawMs, presentMs };
        lastFrameMs = now;
        for (int i = 0; i < 4; ++i)
        {
            sum[i] += value[i];
            if (value[i] > peak[i]) peak[i] = value[i];
        }
        ++frames;
        if (now - windowStartMs < 1000.0) return;

        char buf[256];
        std::snprintf(buf, sizeof(buf),
            "[Perf] frame avg=%.2f max=%.2f ms (%.0f fps) | update avg=%.2f max=%.2f | draw avg=%.2f max=%.2f | present avg=%.2f max=%.2f",
            sum[0] / frames, peak[0], frames * 1000.0 / (now - windowStartMs),
            sum[1] / frames, peak[1], sum[2] / frames, peak[2], sum[3] / frames, peak[3]);
        Line(buf);

        windowStartMs = now;
        frames = 0;
        for (int i = 0; i < 4; ++i) { sum[i] = 0.0; peak[i] = 0.0; }
    }
}
