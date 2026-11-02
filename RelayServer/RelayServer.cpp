/**
 * @file RelayServer.cpp
 * @brief 通り道の係（ネットワーク設計書 3節）。N1 では STUN の受け口だけを持つ。
 *        UDP 3478 と 3479 の2つの口で、STUN の Binding に答える（libjuice の juice_server。TURN の割り当ては使わない）。
 *        口が2つあるのは、宛先によって外向きのポートが変わるかを、クライアントの接続診断が観測するため。
 *        443番の中継（WebSocket）は N2b でここに足す。
 *        起動したら、自分の2つの口に STUN で問い合わせて、答えることを確かめる（自己確認）。通らなければ起動しない。
 *        停止の合図（SIGTERM・Ctrl+C）を受けたら、口を閉じて終わる。
 */
#include "Link/TcpLink.h"    // winsock2.h を先に読む
#include "Link/StopSignal.h"
#include "Net/Stun.h"
#if defined(_WIN32) && !defined(JUICE_STATIC)
#define JUICE_STATIC 1   // Windows は静的ライブラリ（tools/build_libjuice.ps1）。DLL の読み込みにしない
#endif
#include <juice/juice.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <mutex>
#include <random>
#include <string>
#include <thread>

namespace
{
    std::atomic<uint32_t> g_bindings{ 0 };     ///< この1分に答えた Binding の数
    std::atomic<uint32_t> g_logLines{ 0 };     ///< この1分に出した libjuice のログの行の数
    std::atomic<uint32_t> g_suppressed{ 0 };   ///< この1分に出さなかった libjuice のログの行の数
    std::mutex g_logMutex;
    constexpr uint32_t MAX_LOG_LINES_PER_MIN = 20;

    /// @brief libjuice のログ（libjuice の受け口のスレッドから呼ばれる）。Binding に答えた行は数えるだけにする
    ///        （1回ごとに出すとログがあふれる）。警告とエラー（形のおかしい問い合わせなど）も、1分に20行まで
    void OnJuiceLog(juice_log_level_t level, const char* message)
    {
        if (std::strstr(message, "Got STUN binding") != nullptr) { ++g_bindings; return; }
        if (level < JUICE_LOG_LEVEL_WARN) return;
        if (g_logLines.fetch_add(1) >= MAX_LOG_LINES_PER_MIN) { ++g_suppressed; return; }
        std::lock_guard<std::mutex> lock(g_logMutex);
        std::cout << "[Relay] libjuice: " << message << "\n" << std::flush;
    }

    /// @brief 127.0.0.1 の port に STUN で問い合わせ、答えが返るか確かめる
    bool SelfCheck(uint16_t port)
    {
        TcpLink::Socket s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s == TcpLink::BAD_SOCKET) return false;
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(port);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        uint8_t txid[Stun::TXID_SIZE];
        std::random_device rd;
        for (uint8_t& b : txid) b = (uint8_t)rd();
        uint8_t req[Stun::HEADER_SIZE];
        Stun::WriteBindingRequest(req, txid);

        bool ok = false;
        for (int attempt = 0; attempt < 3 && !ok; ++attempt)
        {
            sendto(s, (const char*)req, (int)sizeof(req), 0, (const sockaddr*)&to, sizeof(to));
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(s, &fds);
            timeval tv{ 0, 500000 };
            if (select((int)s + 1, &fds, nullptr, nullptr, &tv) <= 0) continue;
            uint8_t res[Stun::MAX_SIZE];
            const int got = recv(s, (char*)res, (int)sizeof(res), 0);
            uint32_t host = 0;
            uint16_t mappedPort = 0;
            ok = got > 0 && Stun::ReadBindingResponse(res, (size_t)got, txid, host, mappedPort)
                && host == htonl(INADDR_LOOPBACK);
        }
        TcpLink::CloseSocket(s);
        return ok;
    }
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // ログは UTF-8（/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる
    SetConsoleOutputCP(CP_UTF8);
#endif
    uint16_t ports[2] = { 3478, 3479 };
    std::string bindAddress = "0.0.0.0";   // IPv4 の口で受ける（返事の住所を IPv4 の形にする）
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a.rfind("--stun-port=", 0) == 0) ports[0] = (uint16_t)std::stoi(a.substr(12));
        else if (a.rfind("--stun-port2=", 0) == 0) ports[1] = (uint16_t)std::stoi(a.substr(13));
        else if (a.rfind("--bind=", 0) == 0) bindAddress = a.substr(7);
    }

    StopSignal::Install();
    if (!TcpLink::Startup())
    {
        std::cerr << "[Relay] ソケットの初期化に失敗しました\n";
        return 1;
    }
    juice_set_log_handler(OnJuiceLog);
    juice_set_log_level(JUICE_LOG_LEVEL_INFO);   // Binding を数えるため。出す行は OnJuiceLog で絞る

    juice_server_t* servers[2] = {};
    bool started = true;
    for (int i = 0; i < 2 && started; ++i)
    {
        juice_server_config_t config{};   // 認証情報なし ＝ TURN の割り当てを受けない、STUN だけの形
        config.bind_address = bindAddress.c_str();
        config.port = ports[i];
        servers[i] = juice_server_create(&config);
        if (!servers[i])
        {
            std::cerr << "[Relay] STUN の口（UDP " << ports[i] << "）を開けません\n";
            started = false;
        }
    }
    if (started)
    {
        std::cout << "[Relay] 起動完了 STUN: UDP " << ports[0] << "・" << ports[1] << "（TURN なし）\n";
        for (uint16_t port : ports)
        {
            if (SelfCheck(port)) continue;
            std::cerr << "[Relay] 自己確認に失敗しました：STUN " << port << " が答えません\n";
            started = false;
            break;
        }
    }
    if (started)
    {
        std::cout << "[Relay] 自己確認 OK：2つの口が STUN に答えました\n" << std::flush;
        g_bindings = 0;

        auto last = std::chrono::steady_clock::now();
        while (!StopSignal::Requested())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            const auto now = std::chrono::steady_clock::now();
            if (now - last < std::chrono::minutes(1)) continue;
            last = now;
            // 1分ごとの集計。何も無かった分は出さない
            const uint32_t bindings = g_bindings.exchange(0);
            const uint32_t suppressed = g_suppressed.exchange(0);
            g_logLines = 0;
            if (bindings > 0 || suppressed > 0)
            {
                std::lock_guard<std::mutex> lock(g_logMutex);
                std::cout << "[Relay] この1分：STUN の返事 " << bindings << " 件";
                if (suppressed > 0) std::cout << "、出さなかったログ " << suppressed << " 行";
                std::cout << "\n" << std::flush;
            }
        }
        std::cout << "[Relay] 停止の合図を受けました。終了します\n";
    }

    for (juice_server_t* s : servers)
        if (s) juice_server_destroy(s);
    TcpLink::Cleanup();
    if (started) std::cout << "[Relay] 終了しました\n";
    return started ? 0 : 1;
}