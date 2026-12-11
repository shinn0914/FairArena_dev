#pragma once
#include "DbWorker.h"
#include "LiveStore.h"
#include "MatchStore.h"
#include "MetricsDb.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

/**
 * @file Collector.h
 * @brief 集める係。自分のスレッド1本で、各サーバーからの 127.0.0.1:7791（AdminHello・Metrics・Event・Bye）を受け、
 *        1秒ごとに機械の数字を読んで、LiveStore に入れる。MetricsRecorder を渡せば、同じ値と出来事（Event）を DB にも残す。
 *        ゲームサーバーの試合の様子（MatchLive）は MatchStore に、要約（MatchSummary）とつながりの出来事（ConnEvent）は
 *        DB に入れる（版2、M3）。検知（Detection）も DB に入れる（版3、M4b）。1人ずつの通信量（MatchTraffic）も
 *        DB に入れる（版4、A1）。マッチメイカーの組んだ知らせ（MatchCreated）と終わりの知らせ（MatchClosed）は、
 *        DB に書き終えてから返事（Ack）を返す（版5、B2c）。ゲームサーバーの試合の要約も、版6からは同じく DB に書き終えてから
 *        返事を返す（B2d-1）。版1〜版5のサーバーも受ける。
 *
 *        HTTP のスレッドとは別なので、管理ページが重くても数字を取りこぼさない。
 *        形のおかしい物（版違い・大きさ違い・名乗る前の数字）を送ってきた接続は切る。
 */
class Collector
{
public:
    /**
     * @param recorder DB に残す係。nullptr なら残さない（試験など）。止めるまでこの係のスレッドだけが使う
     * @param diskPath 機械のディスクの空きを見る場所（DB を置いているフォルダー）
     */
    Collector(LiveStore& store, MetricsRecorder* recorder, std::string diskPath);
    ~Collector();
    Collector(const Collector&) = delete;
    Collector& operator=(const Collector&) = delete;

    /// @brief nginx の状態の口（"http://127.0.0.1:8081/nginx_status"）を、機械の数字と一緒に1秒ごとに読む。Start の前に呼ぶ
    void SetNginxStatus(const std::string& url) { nginxUrl = url; }
    /// @brief 今の試合を入れる所（M3）。Start の前に呼ぶ。渡さなければ試合の様子は捨てる（要約は DB に入れる）
    void SetMatchStore(MatchStore* store) { matches = store; }
    /// @brief マッチメイカーの組んだ知らせ・終わりの知らせを書く DB 係（版5、B2c）。Start の前に呼ぶ。
    ///        書き終えてから Ack を返す（待たずにループを続け、書き終えたのを毎回見る）。渡さなければ知らせを受けた接続を切る
    void SetLineups(DbWorker* worker) { lineupWorker = worker; }

    /// @brief 127.0.0.1:port で待ち受けて、スレッドを始める。待ち受けられなければ false
    bool Start(uint16_t port);
    /// @brief スレッドを止め、残っている値と出来事を DB 係に渡す（Start していなければ何もしない）
    void Stop();

    /// @brief 同時に受ける接続の上限（サーバーは全部で 6 つほど）
    static constexpr size_t MAX_CONNS = 32;
    /// @brief つないでから名乗るまでの猶予
    static constexpr double HELLO_TIMEOUT_MS = 3000.0;
    /// @brief 1つのサーバーから受ける出来事の、1秒あたりの上限（つながり直した直後の溜まった分も入る大きさ）
    static constexpr int MAX_EVENTS_PER_SEC = 50;

private:
    void Run();

    LiveStore& store;
    MetricsRecorder* recorder;
    std::string diskPath;
    std::string nginxUrl;   ///< 空なら nginx は読まない（手元の開発）
    MatchStore* matches = nullptr;   ///< 今の試合（M3）
    DbWorker* lineupWorker = nullptr;   ///< 組んだ試合を書く DB 係（版5、B2c）
    std::atomic<bool> stopFlag{ false };
    std::thread th;
    struct Impl;          ///< ソケットまわり（winsock2.h をこのヘッダーに持ち込まない）
    std::unique_ptr<Impl> impl;
};
