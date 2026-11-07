/**
 * @file ConnectionDiag.cpp
 * @brief ConnectionDiag の実装。Winsock の UDP と、WinHTTP（プロキシの設定）を使う。
 */
#include <winsock2.h>   // windows.h より先に読む
#include <ws2tcpip.h>
#include <mswsock.h>    // SIO_UDP_CONNRESET
#include <winhttp.h>
#include "Network/ConnectionDiag.h"
#include "Network/RelayRoute.h"   // --proxy の値
#include "Net/RelayBridge.h"
#include "Net/Stun.h"
#include "App/Debug.h"
#include <chrono>
#include <random>
#pragma comment(lib, "winhttp.lib")

namespace
{
    using Clock = std::chrono::steady_clock;
    using State = ConnectionDiag::State;
    using Probe = ConnectionDiag::Probe;
    using Report = ConnectionDiag::Report;

    constexpr int ATTEMPTS = 3;            ///< 1つの問い合わせを送る回数
    constexpr int ATTEMPT_WAIT_MS = 500;   ///< 1回ごとに返事を待つ長さ
    constexpr int LATER_WAIT_MS = 3000;    ///< もう一度 STUN に聞くまでの間
    constexpr int RELAY_OPEN_WAIT_MS = 10000;   ///< 中継が開くのを待つ長さ（プロキシで失敗してから直接も試す）

    int ElapsedMs(Clock::time_point since)
    {
        return (int)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - since).count();
    }

    /// @brief 届いた UDP が、送った問い合わせへの返事か。返事なら p に見えた住所などを入れて true
    using Matcher = bool (*)(const uint8_t* data, size_t size, const void* ctx, Probe& p);

    /// @brief ロビーとゲームサーバーへの問い合わせを組み合わせる番号と、答えるはずのサーバーの種類
    struct DiagCtx
    {
        uint32_t    nonce;
        DiagService service;
    };

    bool MatchDiag(const uint8_t* data, size_t size, const void* ctx, Probe& p)
    {
        const DiagCtx& c = *(const DiagCtx*)ctx;
        DiagReplyPacket r;
        if (!ReadDiagReply(data, size, c.nonce, r) || r.service != c.service) return false;
        p.seen.valid = true;
        p.seen.host = r.observedHost;
        p.seen.port = r.observedPort;
        p.serverVersion = r.protocolVersion;
        return true;
    }

    bool MatchStun(const uint8_t* data, size_t size, const void* ctx, Probe& p)
    {
        const uint8_t(&txid)[Stun::TXID_SIZE] = *(const uint8_t(*)[Stun::TXID_SIZE])ctx;
        uint32_t host = 0;
        uint16_t port = 0;
        if (!Stun::ReadBindingResponse(data, size, txid, host, port)) return false;
        p.seen.valid = true;
        p.seen.host = host;
        p.seen.port = port;
        return true;
    }

    /**
     * @brief host の firstPort〜lastPort に packet を送り、返事を待つ。返事が無ければ 500ms ごとに3回まで送り直す
     *        （返事が1つ来たら終わり）。往復の時間は、返事が来た回の送った時刻から測る
     */
    void Ask(SOCKET sock, uint32_t host, uint16_t firstPort, uint16_t lastPort,
        const uint8_t* packet, size_t packetSize, Matcher match, const void* ctx,
        const std::atomic<bool>& cancel, Probe& p)
    {
        for (int attempt = 1; attempt <= ATTEMPTS && !cancel; ++attempt)
        {
            for (uint32_t port = firstPort; port <= lastPort; ++port)
            {
                sockaddr_in to{};
                to.sin_family = AF_INET;
                to.sin_addr.s_addr = host;
                to.sin_port = htons((uint16_t)port);
                sendto(sock, (const char*)packet, (int)packetSize, 0, (const sockaddr*)&to, sizeof(to));
            }
            const Clock::time_point sent = Clock::now();
            int left = ATTEMPT_WAIT_MS;
            while (left > 0 && !cancel)
            {
                fd_set fds;
                FD_ZERO(&fds);
                FD_SET(sock, &fds);
                timeval tv{ 0, left * 1000 };
                if (select(0, &fds, nullptr, nullptr, &tv) <= 0) break;
                uint8_t buf[Stun::MAX_SIZE];
                sockaddr_in from{};
                int fromLen = sizeof(from);
                const int n = recvfrom(sock, (char*)buf, (int)sizeof(buf), 0, (sockaddr*)&from, &fromLen);
                left = ATTEMPT_WAIT_MS - ElapsedMs(sent);
                // 調べている相手以外から届いたものと、前の問い合わせへの遅れた返事は読み捨てる
                const uint16_t fromPort = ntohs(from.sin_port);
                if (n <= 0 || from.sin_addr.s_addr != host || fromPort < firstPort || fromPort > lastPort) continue;
                if (!match(buf, (size_t)n, ctx, p)) continue;
                p.state = State::Ok;
                p.attempt = attempt;
                p.rttMs = ElapsedMs(sent);
                p.serverPort = fromPort;
                return;
            }
        }
        p.state = State::Failed;
    }

    /// @brief 画面とログに出せる形にする（ASCII 以外は ?）
    std::string Narrow(const wchar_t* w)
    {
        std::string s;
        for (; w && *w; ++w) s += (*w < 0x80) ? (char)*w : '?';
        return s;
    }

    /**
     * @brief Windows のプロキシの設定を読み、このサーバーへ HTTPS でつなぐとき（N2b の中継の入口）に
     *        プロキシを通すかを調べる。自動検出（WPAD）と自動設定（PAC）は、WinHTTP に実際に探させる
     */
    ConnectionDiag::Proxy ReadProxy(const std::string& serverHost, std::string& proxyServer)
    {
        using Proxy = ConnectionDiag::Proxy;
        WINHTTP_CURRENT_USER_IE_PROXY_CONFIG ie{};
        if (!WinHttpGetIEProxyConfigForCurrentUser(&ie)) return Proxy::Unknown;
        Proxy result = Proxy::None;
        if (ie.lpszProxy)
        {
            result = Proxy::Manual;
            proxyServer = Narrow(ie.lpszProxy);
        }
        else if (ie.fAutoDetect || ie.lpszAutoConfigUrl)
        {
            HINTERNET session = WinHttpOpen(L"FAIR ARENA diag", WINHTTP_ACCESS_TYPE_NO_PROXY,
                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            if (session)
            {
                WINHTTP_AUTOPROXY_OPTIONS opt{};
                if (ie.lpszAutoConfigUrl)
                {
                    opt.dwFlags |= WINHTTP_AUTOPROXY_CONFIG_URL;
                    opt.lpszAutoConfigUrl = ie.lpszAutoConfigUrl;
                }
                if (ie.fAutoDetect)
                {
                    opt.dwFlags |= WINHTTP_AUTOPROXY_AUTO_DETECT;
                    opt.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DHCP | WINHTTP_AUTO_DETECT_TYPE_DNS_A;
                }
                opt.fAutoLogonIfChallenged = TRUE;
                const std::wstring url = L"https://" + std::wstring(serverHost.begin(), serverHost.end()) + L"/";
                WINHTTP_PROXY_INFO info{};
                if (WinHttpGetProxyForUrl(session, url.c_str(), &opt, &info))
                {
                    if (info.dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY && info.lpszProxy)
                    {
                        result = Proxy::Auto;
                        proxyServer = Narrow(info.lpszProxy);
                    }
                    if (info.lpszProxy) GlobalFree(info.lpszProxy);
                    if (info.lpszProxyBypass) GlobalFree(info.lpszProxyBypass);
                }
                WinHttpCloseHandle(session);
            }
        }
        if (ie.lpszProxy) GlobalFree(ie.lpszProxy);
        if (ie.lpszProxyBypass) GlobalFree(ie.lpszProxyBypass);
        if (ie.lpszAutoConfigUrl) GlobalFree(ie.lpszAutoConfigUrl);
        return result;
    }

    /**
     * @brief 443番の中継を開き、中継を通してロビーに問い合わせる（N2b）。
     *        ゲームと同じ橋（Net/RelayBridge.h）を、この調べもの専用に1つ作る
     */
    void AskRelay(const std::string& serverHost, const std::atomic<bool>& cancel,
        Probe& p, ConnectionDiag::RelayPath& path, std::string& error)
    {
        Relay::Bridge bridge;
        Relay::Bridge::Options o;
        o.host = serverHost;
        o.proxy = RelayRoute::ProxyOption();
        bridge.Start(o);
        const Clock::time_point start = Clock::now();
        while (!cancel && ElapsedMs(start) < RELAY_OPEN_WAIT_MS)
        {
            const Relay::Bridge::State st = bridge.GetState();
            if (st == Relay::Bridge::State::Open || st == Relay::Bridge::State::Failed) break;
            Sleep(50);
        }
        if (bridge.GetState() != Relay::Bridge::State::Open)
        {
            p.state = State::Failed;
            error = bridge.LastError();   // 空なら、待ちきれなかった
            return;
        }
        path = (ConnectionDiag::RelayPath)bridge.GetRoute();

        // 橋の手元の口へ、ロビーへの問い合わせを送る（ゲームの ENet の代わりに、この問い合わせが中継を通る）
        const uint16_t local = bridge.LocalPortFor(ConnectionDiag::LOBBY_PORT);
        const SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (local == 0 || sock == INVALID_SOCKET)
        {
            if (sock != INVALID_SOCKET) closesocket(sock);
            p.state = State::Failed;
            return;
        }
        sockaddr_in me{};
        me.sin_family = AF_INET;
        me.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(sock, (const sockaddr*)&me, sizeof(me));
        DiagProbePacket packet;
        packet.nonce = (uint32_t)std::random_device{}();
        const DiagCtx ctx{ packet.nonce, DiagService::Lobby };
        Ask(sock, htonl(INADDR_LOOPBACK), local, local, (const uint8_t*)&packet, sizeof(packet), MatchDiag, &ctx, cancel, p);
        closesocket(sock);
    }

    /// @brief ログに残す1項目（住所は残さない）
    std::string LogProbe(const char* name, const Probe& p)
    {
        std::string s = std::string(" ") + name + "=";
        switch (p.state)
        {
        case State::Ok:      return s + "ok(" + std::to_string(p.serverPort) + "," + std::to_string(p.rttMs) + "ms,#" + std::to_string(p.attempt) + ")";
        case State::Failed:  return s + "none";
        case State::Skipped: return s + "skipped";
        default:             return s + "?";
        }
    }
}

ConnectionDiag::~ConnectionDiag()
{
    shared->cancel = true;
    // スレッドは自分の Shared を持っているので、待たずに抜けてよい（プロキシの自動検出は止められない）
    if (worker.joinable()) worker.detach();
}

void ConnectionDiag::Start(const std::string& serverHost)
{
    if (worker.joinable()) return;
    worker = std::thread(Run, shared, serverHost);
}

ConnectionDiag::Report ConnectionDiag::Snapshot() const
{
    std::lock_guard<std::mutex> lock(shared->mutex);
    return shared->report;
}

void ConnectionDiag::Run(std::shared_ptr<Shared> s, std::string serverHost)
{
    auto update = [&](auto&& change)
        {
            std::lock_guard<std::mutex> lock(s->mutex);
            change(s->report);
        };
    std::mt19937 rng(std::random_device{}());

    WSADATA wsa{};
    const bool wsaOk = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);

    // サーバーの住所（IPv4）
    uint32_t host = 0;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* found = nullptr;
    if (wsaOk && getaddrinfo(serverHost.c_str(), nullptr, &hints, &found) == 0 && found)
    {
        host = ((const sockaddr_in*)found->ai_addr)->sin_addr.s_addr;
        freeaddrinfo(found);
    }
    const SOCKET sock = (host != 0) ? socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP) : INVALID_SOCKET;
    if (sock == INVALID_SOCKET)
    {
        update([](Report& r)
            {
                r.resolveFailed = true;
                r.lobby.state = r.game.state = r.stunA.state = r.stunB.state = r.stunLater.state = State::Failed;
            });
    }
    else
    {
        // 止めている組のポート（7800〜7803 のうち2つ）からの「届かない」の知らせで、受信が失敗しないようにする
        BOOL reportReset = FALSE;
        DWORD bytes = 0;
        WSAIoctl(sock, SIO_UDP_CONNRESET, &reportReset, sizeof(reportReset), nullptr, 0, &bytes, nullptr, nullptr);
        sockaddr_in any{};
        any.sin_family = AF_INET;
        bind(sock, (const sockaddr*)&any, sizeof(any));

        // 手元の住所：サーバーへ向かうときに使われる手元の IP と、問い合わせに使うポート
        DiagEndpoint local;
        sockaddr_in me{};
        int meLen = sizeof(me);
        getsockname(sock, (sockaddr*)&me, &meLen);
        local.port = ntohs(me.sin_port);
        const SOCKET route = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = host;
        to.sin_port = htons(LOBBY_PORT);
        if (route != INVALID_SOCKET && connect(route, (const sockaddr*)&to, sizeof(to)) == 0)   // UDP の connect は何も送らない
        {
            sockaddr_in via{};
            int viaLen = sizeof(via);
            if (getsockname(route, (sockaddr*)&via, &viaLen) == 0)
            {
                local.host = via.sin_addr.s_addr;
                local.valid = true;
            }
        }
        if (route != INVALID_SOCKET) closesocket(route);
        update([&](Report& r) { r.local = local; });

        auto askDiag = [&](Probe Report::* field, uint16_t first, uint16_t last, DiagService service)
            {
                update([&](Report& r) { (r.*field).state = State::Running; });
                DiagProbePacket packet;
                packet.nonce = rng();
                const DiagCtx ctx{ packet.nonce, service };
                Probe p;
                Ask(sock, host, first, last, (const uint8_t*)&packet, sizeof(packet), MatchDiag, &ctx, s->cancel, p);
                update([&](Report& r) { r.*field = p; });
                return p.state == State::Ok;
            };
        auto askStun = [&](Probe Report::* field, uint16_t port)
            {
                update([&](Report& r) { (r.*field).state = State::Running; });
                uint8_t txid[Stun::TXID_SIZE];
                for (uint8_t& b : txid) b = (uint8_t)rng();
                uint8_t request[Stun::HEADER_SIZE];
                Stun::WriteBindingRequest(request, txid);
                Probe p;
                Ask(sock, host, port, port, request, sizeof(request), MatchStun, &txid, s->cancel, p);
                update([&](Report& r) { r.*field = p; });
                return p.state == State::Ok;
            };

        const bool lobbyOk = askDiag(&Report::lobby, LOBBY_PORT, LOBBY_PORT, DiagService::Lobby);
        const bool gameOk = askDiag(&Report::game, GAME_PORT_FIRST, GAME_PORT_LAST, DiagService::Game);
        const bool stunOk = askStun(&Report::stunA, STUN_PORT_A);
        if (lobbyOk || gameOk || stunOk)
        {
            askStun(&Report::stunB, STUN_PORT_B);
            // 数秒あけて、もう一度同じ宛先に聞く（時間で外向きの住所が変わるか）
            update([](Report& r) { r.stunLater.state = State::Running; });
            for (int waited = 0; waited < LATER_WAIT_MS && !s->cancel; waited += 100) Sleep(100);
            askStun(&Report::stunLater, STUN_PORT_A);
        }
        else
        {
            // どこにも届かない回線で、同じことを繰り返して待たせない
            update([](Report& r) { r.stunB.state = r.stunLater.state = State::Skipped; });
        }
        closesocket(sock);
    }

    // プロキシの設定（自動検出は数秒かかることがあるので最後に）
    update([](Report& r) { r.proxyState = State::Running; });
    std::string proxyServer;
    const Proxy proxy = s->cancel ? Proxy::Unknown : ReadProxy(serverHost, proxyServer);
    update([&](Report& r)
        {
            r.proxy = proxy;
            r.proxyServer = proxyServer;
            r.proxyState = (proxy == Proxy::Unknown) ? State::Failed : State::Ok;
            r.relay.state = State::Running;
        });

    // 443番の中継（N2b）：UDP が届かない回線でも、中継で遊べるか
    Probe relay;
    RelayPath relayPath = RelayPath::None;
    std::string relayError;
    if (wsaOk && !s->cancel) AskRelay(serverHost, s->cancel, relay, relayPath, relayError);
    else relay.state = State::Skipped;
    update([&](Report& r)
        {
            r.relay = relay;
            r.relayPath = relayPath;
            r.relayError = relayError;
            r.done = true;
        });

    const Report r = [&] { std::lock_guard<std::mutex> lock(s->mutex); return s->report; }();
    Debug::Log("[Diag] done" + LogProbe("lobby", r.lobby) + LogProbe("game", r.game) + LogProbe("stun3478", r.stunA)
        + LogProbe("stun3479", r.stunB) + LogProbe("stunLater", r.stunLater)
        + " proxy=" + std::to_string((int)r.proxy) + LogProbe("relay", r.relay) + " path=" + std::to_string((int)r.relayPath)
        + (r.resolveFailed ? " (resolve failed)" : ""));
    if (wsaOk) WSACleanup();
}