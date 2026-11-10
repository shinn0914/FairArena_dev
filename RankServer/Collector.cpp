/**
 * @file Collector.cpp
 * @brief 集める係（7791 と機械の数字）。
 */
#include "Link/TcpLink.h"   // winsock2.h を先に読む
#include "Collector.h"
#include "HostStats.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

namespace
{
    int64_t UnixMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    }

    double SteadyMs()
    {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    }

    /// @brief 1本の接続と、名乗った中身
    struct Peer
    {
        std::unique_ptr<TcpLink::Conn> conn = std::make_unique<TcpLink::Conn>();
        bool named = false;
        bool bye = false;
        ServiceKind kind = ServiceKind::GameServer;
        uint16_t port = 0;
        uint64_t instanceId = 0;
        double openedMs = 0.0;
    };

    std::string Name(ServiceKind kind, uint16_t port)
    {
        return std::string(Metrics::KindName((Metrics::Kind)kind)) + ":" + std::to_string(port);
    }
}

struct Collector::Impl
{
    TcpLink::Listener listener;
    std::vector<Peer> peers;
    bool wsa = false;
};

Collector::Collector(LiveStore& store, std::string diskPath) : store(store), diskPath(std::move(diskPath)), impl(std::make_unique<Impl>()) {}

Collector::~Collector()
{
    Stop();
#ifdef _WIN32
    if (impl->wsa) WSACleanup();
#endif
}

bool Collector::Start(uint16_t port)
{
    if (th.joinable()) return false;
#ifdef _WIN32
    if (!impl->wsa)
    {
        WSADATA w;
        if (WSAStartup(MAKEWORD(2, 2), &w) != 0) return false;
        impl->wsa = true;
    }
#endif
    if (!impl->listener.Open(port)) return false;
    stopFlag = false;
    th = std::thread([this] { Run(); });
    return true;
}

void Collector::Stop()
{
    stopFlag = true;
    if (th.joinable()) th.join();
    impl->listener.Close();
    impl->peers.clear();
}

void Collector::Run()
{
    HostStats hostStats(diskPath);
    double nextHostMs = 0.0;
    std::vector<Peer>& peers = impl->peers;

    while (!stopFlag)
    {
        const double steady = SteadyMs();
        const int64_t now = UnixMs();

        // 新しい接続
        for (TcpLink::Socket s; (s = impl->listener.Accept()) != TcpLink::BAD_SOCKET; )
        {
            if (peers.size() >= MAX_CONNS) { TcpLink::CloseSocket(s); continue; }
            Peer p;
            p.conn->Attach(s, steady);
            p.openedMs = steady;
            peers.push_back(std::move(p));
        }

        // 届いた物を読む
        for (Peer& p : peers)
        {
            p.conn->Poll(steady, [&](uint8_t type, const uint8_t* body, size_t size) {
                switch ((AdminType)type)
                {
                case AdminType::Hello:
                {
                    AdminHello h{};
                    if (p.named || size != sizeof(AdminHello)) { p.conn->Close(); return; }
                    std::memcpy(&h, body, sizeof(h));
                    if (h.linkVersion != ADMIN_LINK_VERSION || AdminMetricsSize(h.kind) == 0)
                    {
                        std::printf("[Rank] 管理の連絡口：版か種類の違う名乗りを断りました（版 %u・種類 %u・ポート %u）\n",
                            (unsigned)h.linkVersion, (unsigned)h.kind, (unsigned)h.port);
                        p.conn->Close();
                        return;
                    }
                    p.named = true;
                    p.kind = h.kind;
                    p.port = h.port;
                    p.instanceId = h.instanceId;
                    store.OnHello(h, now);
                    std::printf("[Rank] 管理の連絡口：%s がつながりました\n", Name(p.kind, p.port).c_str());
                    break;
                }
                case AdminType::Metrics:
                    if (!p.named)
                    {
                        std::printf("[Rank] 管理の連絡口：名乗る前に数字を送ってきたので切りました\n");
                        p.conn->Close();
                    }
                    else if (!store.OnMetrics(p.kind, p.port, p.instanceId, body, size, now))
                    {
                        std::printf("[Rank] 管理の連絡口：%s が大きさの違う数字を送ってきたので切りました（%u バイト）\n",
                            Name(p.kind, p.port).c_str(), (unsigned)size);
                        p.conn->Close();
                    }
                    break;
                case AdminType::Bye:
                    if (p.named)
                    {
                        store.OnBye(p.kind, p.port, p.instanceId, now);
                        p.bye = true;
                        std::printf("[Rank] 管理の連絡口：%s が停止の合図で止まりました\n", Name(p.kind, p.port).c_str());
                    }
                    p.conn->Close();
                    break;
                default:
                    p.conn->Close();
                    break;
                }
                });

            if (!p.named && p.conn->IsOpen() && steady - p.openedMs > HELLO_TIMEOUT_MS) p.conn->Close();   // 名乗らない
        }

        // 切れた接続を片付ける
        for (auto it = peers.begin(); it != peers.end(); )
        {
            if (it->conn->IsOpen()) { ++it; continue; }
            if (it->named && !it->bye)
            {
                store.OnDisconnect(it->kind, it->port, it->instanceId, now);
                std::printf("[Rank] 管理の連絡口：%s が切れました\n", Name(it->kind, it->port).c_str());
            }
            it = peers.erase(it);
        }
        std::fflush(stdout);

        // 1秒ごとに機械の数字
        if (steady >= nextHostMs)
        {
            Metrics::Values v;
            std::vector<float> cores;
            hostStats.Sample(v, cores);
            store.OnHost(v, cores, now);
            nextHostMs = (nextHostMs == 0.0 || steady - nextHostMs > 1000.0) ? steady + 1000.0 : nextHostMs + 1000.0;
        }

        // 何か届くか、次に機械を読む時刻か、止める合図を見る時刻（200ms）まで眠る
        std::vector<TcpLink::Socket> socks;
        socks.push_back(impl->listener.Handle());
        for (const Peer& p : peers) socks.push_back(p.conn->Handle());
        int waitMs = (int)(nextHostMs - SteadyMs());
        if (waitMs > 200) waitMs = 200;
        if (waitMs < 1) waitMs = 1;
        TcpLink::WaitReadable(socks, waitMs);
    }
}