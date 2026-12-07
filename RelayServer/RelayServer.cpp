/**
 * @file RelayServer.cpp
 * @brief 通り道の係（ネットワーク設計書 3節・7節）。STUN の受け口（N1）と、443番の中継（N2b）を持つ。
 *        STUN：UDP 3478 と 3479 の2つの口で、STUN の Binding に答える（libjuice の juice_server。TURN の割り当ては使わない）。
 *        口が2つあるのは、宛先によって外向きのポートが変わるかを、クライアントの接続診断が観測するため。
 *        中継：UDP が通らない回線のクライアントが、TCP 443 の WebSocket（nginx が TLS を受けて /relay をここへ渡す）で
 *        ENet の UDP を送ってくる。1本の WebSocket につき UDP の口を1つ開け、127.0.0.1 のロビーとゲームサーバーへ
 *        そのまま送り、返事を WebSocket で返す（形は Net/RelayFrame.h）。待ち受けは 127.0.0.1:7810 だけ（cpp-httplib）。
 *        起動したら、自分の2つの口に STUN で問い合わせて、答えることを確かめる（自己確認）。通らなければ起動しない。
 *        停止の合図（SIGTERM・Ctrl+C）を受けたら、口を閉じて終わる。
 */
#include "Link/TcpLink.h"    // winsock2.h を先に読む
#include "Link/AdminLink.h"
#include "Link/StopSignal.h"
#include "Net/RelayFrame.h"
#include "Net/Stun.h"
#if defined(_WIN32) && !defined(JUICE_STATIC)
#define JUICE_STATIC 1   // Windows は静的ライブラリ（tools/build_libjuice.ps1）。DLL の読み込みにしない
#endif
#include <juice/juice.h>
// WebSocket の1メッセージの上限（Relay::MAX_MESSAGE と同じ）。超えたら httplib が接続を閉じる
#define CPPHTTPLIB_WEBSOCKET_MAX_PAYLOAD_LENGTH 1402
#include <httplib.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>

static_assert(CPPHTTPLIB_WEBSOCKET_MAX_PAYLOAD_LENGTH == Relay::MAX_MESSAGE, "WebSocket の上限を Relay::MAX_MESSAGE とそろえる");

namespace
{
    std::atomic<uint64_t> g_bindings{ 0 };     ///< 答えた Binding の数（合計。1分の集計と管理の数字は差を取る）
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

    // ---- 443番の中継（N2b） ----

    // 上限（設計書 7節。遊んでから決め直す）
    constexpr int      MAX_SESSIONS = 64;            ///< 同時に中継する WebSocket の数
    constexpr int      MAX_PER_IP = 4;               ///< 同じ IP からの数（同じ家・学校から数人まで）
    constexpr int      IDLE_SEC = 30;                ///< 何も来なければ切る（ENet は試合の外でも 0.5 秒ごとに ping を送る）

    std::atomic<int> g_sessions{ 0 };
    std::mutex g_ipMutex;
    std::map<std::string, int> g_perIp;              ///< 中継中の数（IP ごと）
    std::atomic<uint32_t> g_nextId{ 1 };

    // 数え物の合計（起動してから。1分の集計と、毎秒の管理の数字は、それぞれ前の写しとの差を出す）
    std::atomic<uint64_t> g_msgsUp{ 0 }, g_msgsDown{ 0 }, g_bytesUp{ 0 }, g_bytesDown{ 0 };
    std::atomic<uint64_t> g_dropped{ 0 }, g_rejected{ 0 };

    /// @brief 数え物の合計の写し
    struct Totals
    {
        uint64_t bindings = 0, msgsUp = 0, msgsDown = 0, bytesUp = 0, bytesDown = 0, dropped = 0, rejected = 0;

        static Totals Now()
        {
            Totals t;
            t.bindings = g_bindings; t.msgsUp = g_msgsUp; t.msgsDown = g_msgsDown;
            t.bytesUp = g_bytesUp; t.bytesDown = g_bytesDown; t.dropped = g_dropped; t.rejected = g_rejected;
            return t;
        }
        Totals operator-(const Totals& o) const
        {
            Totals d;
            d.bindings = bindings - o.bindings; d.msgsUp = msgsUp - o.msgsUp; d.msgsDown = msgsDown - o.msgsDown;
            d.bytesUp = bytesUp - o.bytesUp; d.bytesDown = bytesDown - o.bytesDown;
            d.dropped = dropped - o.dropped; d.rejected = rejected - o.rejected;
            return d;
        }
    };

    /// @brief 送り元の IP。nginx が付ける X-Real-IP（無ければ直接つないできた相手。手元の試験のとき）
    std::string ClientIp(const httplib::Request& req)
    {
        const std::string real = req.get_header_value("X-Real-IP");
        return real.empty() ? req.remote_addr : real;
    }

    /// @brief 中継の枠を1つ取る（取れなければ ok が false）。消えるときに返す
    struct Slot
    {
        std::string ip;
        bool ok = false;
        explicit Slot(const std::string& clientIp) : ip(clientIp)
        {
            std::lock_guard<std::mutex> lock(g_ipMutex);
            int& n = g_perIp[ip];
            if (g_sessions.load() >= MAX_SESSIONS || n >= MAX_PER_IP)
            {
                if (n == 0) g_perIp.erase(ip);
                return;
            }
            ++n;
            ++g_sessions;
            ok = true;
        }
        ~Slot()
        {
            if (!ok) return;
            std::lock_guard<std::mutex> lock(g_ipMutex);
            if (--g_perIp[ip] <= 0) g_perIp.erase(ip);
            --g_sessions;
        }
    };

    /// @brief 枠が空いているか（WebSocket に切り替える前に、HTTP の返事で断るため）。0 なら空いている
    int RejectStatus(const std::string& ip)
    {
        std::lock_guard<std::mutex> lock(g_ipMutex);
        if (g_sessions.load() >= MAX_SESSIONS) return 503;
        auto it = g_perIp.find(ip);
        if (it != g_perIp.end() && it->second >= MAX_PER_IP) return 429;
        return 0;
    }

    /// @brief ロビー・ゲームサーバーからの返事を WebSocket へ返す（接続ごとのスレッド）
    void PumpDown(TcpLink::Socket udp, httplib::ws::WebSocket& ws, std::atomic<bool>& done, uint64_t& bytesDown)
    {
        char buf[Relay::MAX_DATAGRAM + 1];
        while (!done)
        {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(udp, &fds);
            timeval tv{ 0, 200000 };   // 終わりの合図を見るため、0.2 秒ごとに起きる
            if (select((int)udp + 1, &fds, nullptr, nullptr, &tv) <= 0) continue;
            sockaddr_in from{};
            socklen_t fromLen = sizeof(from);
            const int n = recvfrom(udp, buf, (int)sizeof(buf), 0, (sockaddr*)&from, &fromLen);
            if (n <= 0 || n > (int)Relay::MAX_DATAGRAM) continue;
            // 127.0.0.1 のロビーとゲームサーバーからのものだけ返す
            const uint16_t port = ntohs(from.sin_port);
            if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK) || !Relay::IsAllowedPort(port)) continue;
            const std::string msg = Relay::Pack(port, buf, (size_t)n);
            if (!ws.send(msg.data(), msg.size())) { done = true; break; }
            bytesDown += (uint64_t)n;
            ++g_msgsDown;
            g_bytesDown += (uint64_t)n;
        }
    }

    /// @brief 1本の WebSocket を中継する（httplib のスレッドから呼ばれ、切れるまで戻らない）
    void RunSession(const httplib::Request& req, httplib::ws::WebSocket& ws)
    {
        const std::string ip = ClientIp(req);
        Slot slot(ip);
        if (!slot.ok)
        {
            ++g_rejected;   // 切り替えの前の確かめと、ここの間に埋まった
            ws.close(httplib::ws::CloseStatus::PolicyViolation, "busy");
            return;
        }
        // ロビーとゲームサーバーへ送る口。127.0.0.1 の空いているポート（ENet からは、この口が1人のプレイヤーに見える）
        TcpLink::Socket udp = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (udp == TcpLink::BAD_SOCKET || bind(udp, (const sockaddr*)&local, sizeof(local)) != 0)
        {
            if (udp != TcpLink::BAD_SOCKET) TcpLink::CloseSocket(udp);
            ws.close(httplib::ws::CloseStatus::InternalError, "socket");
            return;
        }

        const uint32_t id = g_nextId++;
        {
            std::lock_guard<std::mutex> lock(g_logMutex);
            std::cout << "[Relay] 中継 #" << id << " 開始 IP=" << ip << "（中継中 " << g_sessions.load() << "）\n" << std::flush;
        }
        const auto start = std::chrono::steady_clock::now();
        std::atomic<bool> done{ false };
        uint64_t bytesUp = 0, bytesDown = 0;
        uint32_t dropped = 0;
        std::thread pump(PumpDown, udp, std::ref(ws), std::ref(done), std::ref(bytesDown));

        // 1秒ごとに起きて、停止の合図と、何も来ない時間を見る
        ws.set_read_timeout(1);
        const char* reason = "切れた";   // 相手が閉じた・大きすぎるメッセージ・WebSocket の形の誤り（httplib が閉じる）
        // クライアントから受ける量の上限（Relay::RATE_*・BURST_*。止まった後の吐き出しはまとめて通す）
        Relay::RateBucket msgBucket(Relay::RATE_MSGS_PER_SEC, Relay::BURST_MSGS);
        Relay::RateBucket byteBucket(Relay::RATE_BYTES_PER_SEC, Relay::BURST_BYTES);
        int idleSec = 0;
        std::string msg;
        while (!done)
        {
            const httplib::ws::ReadResult r = ws.read(msg);
            if (r == httplib::ws::Timeout)
            {
                if (StopSignal::Requested()) { reason = "中継の停止"; ws.close(httplib::ws::CloseStatus::GoingAway, "restart"); break; }
                if (++idleSec >= IDLE_SEC) { reason = "何も来ない"; ws.close(httplib::ws::CloseStatus::GoingAway, "idle"); break; }
                continue;
            }
            // httplib 0.67.0 から、stop() が読み待ちの WebSocket を閉じる（1001）。止めの合図の後に Fail で起きたら、止めたのはこちら
            if (r == httplib::ws::Fail) { if (StopSignal::Requested()) reason = "中継の停止"; break; }
            idleSec = 0;
            if (r == httplib::ws::Text) { reason = "文字のメッセージ"; ws.close(httplib::ws::CloseStatus::UnsupportedData, "binary only"); break; }
            uint16_t port = 0;
            const char* data = nullptr;
            size_t size = 0;
            if (!Relay::Unpack(msg, port, data, size)) { reason = "形が違う"; ws.close(httplib::ws::CloseStatus::ProtocolError, "frame"); break; }
            if (!Relay::IsAllowedPort(port)) { reason = "許していない宛先"; ws.close(httplib::ws::CloseStatus::PolicyViolation, "port"); break; }

            // 上限を超えた分は捨てる（ENet が送り直すか、次の入力で埋まる）
            const double nowSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            msgBucket.Refill(nowSec);
            byteBucket.Refill(nowSec);
            if (!msgBucket.CanSpend(1.0) || !byteBucket.CanSpend((double)size)) { ++dropped; ++g_dropped; continue; }
            msgBucket.Spend(1.0);
            byteBucket.Spend((double)size);

            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            to.sin_port = htons(port);
            sendto(udp, data, (int)size, 0, (const sockaddr*)&to, sizeof(to));
            bytesUp += size;
            ++g_msgsUp;
            g_bytesUp += size;
        }
        if (done) reason = "返事を送れない";
        done = true;
        pump.join();
        TcpLink::CloseSocket(udp);

        const long long secs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
        std::lock_guard<std::mutex> lock(g_logMutex);
        std::cout << "[Relay] 中継 #" << id << " 終了 IP=" << ip << " 理由=" << reason << " 時間=" << secs << "秒"
            << " 上り=" << bytesUp / 1024 << "KB 下り=" << bytesDown / 1024 << "KB";
        if (dropped > 0) std::cout << " 捨てた=" << dropped;
        std::cout << "\n" << std::flush;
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
    int relayPort = Relay::LOCAL_PORT;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a.rfind("--stun-port=", 0) == 0) ports[0] = (uint16_t)std::stoi(a.substr(12));
        else if (a.rfind("--stun-port2=", 0) == 0) ports[1] = (uint16_t)std::stoi(a.substr(13));
        else if (a.rfind("--bind=", 0) == 0) bindAddress = a.substr(7);
        else if (a.rfind("--relay-port=", 0) == 0) relayPort = std::stoi(a.substr(13));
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

    // 中継の WebSocket。127.0.0.1 だけで待つ（外からは nginx の /relay を通ってだけ届く）
    httplib::Server relay;
    std::thread relayThread;
    if (started)
    {
        // WebSocket は切れるまでスレッドを1つ使うので、上限の数より多く用意する
        relay.new_task_queue = [] { return new httplib::ThreadPool(8, MAX_SESSIONS + 16); };
        relay.set_tcp_nodelay(true);              // 小さなパケットをまとめて待たない（遅れを増やさない）
        relay.set_websocket_ping_interval(0);     // 生きているかは、IDLE_SEC の間に何か届くかで見る
        relay.set_payload_max_length(1024);       // HTTP の本文を受け取る所は無い
        relay.set_pre_routing_handler([](const httplib::Request& req, httplib::Response& res)
            {
                // WebSocket に切り替える前に、HTTP の返事で断る（クライアントが理由を出せるように）
                if (req.path != Relay::PATH) return httplib::Server::HandlerResponse::Unhandled;
                int status = 0;
                if (!Relay::OffersSubprotocol(req.get_header_value("Sec-WebSocket-Protocol"))) status = 400;
                else status = RejectStatus(ClientIp(req));
                if (status == 0) return httplib::Server::HandlerResponse::Unhandled;
                if (status != 400) ++g_rejected;
                res.status = status;
                res.set_content(status == 400 ? "subprotocol\n" : status == 429 ? "too many from this address\n" : "busy\n", "text/plain");
                return httplib::Server::HandlerResponse::Handled;
            });
        relay.WebSocket(Relay::PATH, RunSession,
            [](const std::vector<std::string>& offered)
            {
                for (const std::string& p : offered)
                    if (p == Relay::SUBPROTOCOL) return std::string(Relay::SUBPROTOCOL);
                return std::string();
            });
        if (!relay.bind_to_port("127.0.0.1", relayPort))
        {
            std::cerr << "[Relay] 中継の口（TCP 127.0.0.1:" << relayPort << "）を開けません\n";
            started = false;
        }
        else
        {
            relayThread = std::thread([&relay] { relay.listen_after_bind(); });
        }
    }

    if (started)
    {
        std::cout << "[Relay] 起動完了 STUN: UDP " << ports[0] << "・" << ports[1] << "（TURN なし）"
            << " 中継: TCP 127.0.0.1:" << relayPort << Relay::PATH << "\n";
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


        // ランクサーバーへ毎秒の数字を送る（管理ページ）。つながらなくても中継には関係しない
        AdminLink admin;
        admin.Configure("[Relay]", ServiceKind::Relay, (uint16_t)relayPort, 0, 0, 0, __DATE__ " " __TIME__);
        auto steadyMs = [](std::chrono::steady_clock::time_point t) {
            return std::chrono::duration<double, std::milli>(t.time_since_epoch()).count();
            };

        auto last = std::chrono::steady_clock::now();
        auto lastSecond = last;
        Totals minuteBase = Totals::Now(), secondBase = minuteBase;
        while (!StopSignal::Requested())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            const auto now = std::chrono::steady_clock::now();
            admin.Update(steadyMs(now));
            if (now - lastSecond >= std::chrono::seconds(1))
            {
                lastSecond = now;
                const Totals t = Totals::Now(), d = t - secondBase;
                secondBase = t;
                AdminRelayMetrics am{};
                am.sessions = (uint16_t)g_sessions.load();
                am.maxSessions = (uint16_t)MAX_SESSIONS;
                am.msgsUp = (uint32_t)d.msgsUp;
                am.msgsDown = (uint32_t)d.msgsDown;
                am.bytesUp = (uint32_t)d.bytesUp;
                am.bytesDown = (uint32_t)d.bytesDown;
                am.dropped = (uint32_t)d.dropped;
                am.rejected = (uint32_t)d.rejected;
                am.stunBindings = (uint32_t)d.bindings;
                admin.SendMetrics(am, steadyMs(now));
            }
            if (now - last < std::chrono::minutes(1)) continue;
            last = now;
            // 1分ごとの集計。何も無かった分は出さない
            const Totals t = Totals::Now(), d = t - minuteBase;
            minuteBase = t;
            const uint64_t bindings = d.bindings;
            const uint32_t suppressed = g_suppressed.exchange(0);
            g_logLines = 0;
            const uint64_t msgsUp = d.msgsUp, msgsDown = d.msgsDown;
            const uint64_t bytesUp = d.bytesUp, bytesDown = d.bytesDown;
            const uint64_t dropped = d.dropped, rejected = d.rejected;
            const int sessions = g_sessions.load();
            if (bindings > 0 || suppressed > 0)
            {
                std::lock_guard<std::mutex> lock(g_logMutex);
                std::cout << "[Relay] この1分：STUN の返事 " << bindings << " 件";
                if (suppressed > 0) std::cout << "、出さなかったログ " << suppressed << " 行";
                std::cout << "\n" << std::flush;
            }
            if (sessions > 0 || msgsUp > 0 || msgsDown > 0 || rejected > 0)
            {
                std::lock_guard<std::mutex> lock(g_logMutex);
                std::cout << "[Relay] この1分：中継中 " << sessions << " 本、上り " << msgsUp << " 件 " << bytesUp / 1024
                    << "KB、下り " << msgsDown << " 件 " << bytesDown / 1024 << "KB";
                if (dropped > 0) std::cout << "、上限で捨てた " << dropped << " 件";
                if (rejected > 0) std::cout << "、断った接続 " << rejected << " 本";
                std::cout << "\n" << std::flush;
            }
            // 上限に当たった分は、管理ページの「攻撃の兆し」にも出す（1分に1件まで）
            if (rejected > 0 || dropped > 0)
                admin.SendEvent(1, "relay_limited", "この1分に、上限で断った接続 " + std::to_string(rejected) +
                    " 本、上限で捨てたメッセージ " + std::to_string(dropped) + " 件");
        }
        std::cout << "[Relay] 停止の合図を受けました。終了します\n";
        admin.SendBye(steadyMs(std::chrono::steady_clock::now()));   // 管理ページに「落ちた」ではなく「止めた」と出す
    }

    relay.stop();
    if (relayThread.joinable()) relayThread.join();
    for (juice_server_t* s : servers)
        if (s) juice_server_destroy(s);
    TcpLink::Cleanup();
    if (started) std::cout << "[Relay] 終了しました\n";
    return started ? 0 : 1;
}