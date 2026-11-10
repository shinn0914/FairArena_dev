#pragma once
#include "LiveStore.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

/**
 * @file Collector.h
 * @brief 集める係。自分のスレッド1本で、各サーバーからの 127.0.0.1:7791（AdminHello・Metrics・Bye）を受け、
 *        1秒ごとに機械の数字を読んで、LiveStore に入れる。
 *
 *        HTTP のスレッドとは別なので、管理ページが重くても数字を取りこぼさない。
 *        形のおかしい物（版違い・大きさ違い・名乗る前の数字）を送ってきた接続は切る。
 */
class Collector
{
public:
    /// @param diskPath 機械のディスクの空きを見る場所（DB を置いているフォルダー）
    Collector(LiveStore& store, std::string diskPath);
    ~Collector();
    Collector(const Collector&) = delete;
    Collector& operator=(const Collector&) = delete;

    /// @brief 127.0.0.1:port で待ち受けて、スレッドを始める。待ち受けられなければ false
    bool Start(uint16_t port);
    /// @brief スレッドを止める（Start していなければ何もしない）
    void Stop();

    /// @brief 同時に受ける接続の上限（サーバーは全部で 6 つほど）
    static constexpr size_t MAX_CONNS = 32;
    /// @brief つないでから名乗るまでの猶予
    static constexpr double HELLO_TIMEOUT_MS = 3000.0;

private:
    void Run();

    LiveStore& store;
    std::string diskPath;
    std::atomic<bool> stopFlag{ false };
    std::thread th;
    struct Impl;          ///< ソケットまわり（winsock2.h をこのヘッダーに持ち込まない）
    std::unique_ptr<Impl> impl;
};
