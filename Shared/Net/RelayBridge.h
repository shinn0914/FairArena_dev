#pragma once
#ifdef _WIN32
#include <winsock2.h>   // windows.h より先に読む
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include "Net/RelayFrame.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "ws2_32.lib")

/**
 * @file RelayBridge.h
 * @brief 443番の中継（N2b）のクライアント側の橋。ENet は 127.0.0.1 の口へ UDP を送り、橋がそれを WebSocket で
 *        RelayServer へ運ぶ（形は Net/RelayFrame.h）。返事は送り元のポートで、どの口から ENet へ返すかを決める。
 *        WebSocket は WinHTTP なので、Windows のプロキシの設定・自動設定（WPAD・PAC）・統合認証（NTLM・Negotiate）に従う。
 *        その道で開けなければ、プロキシを通さずにも試す（暗号を開いて検査するプロキシは証明書の確認で落ちるが、
 *        443 へは直接出られる回線がある。HAL の有線で確かめた）。
 *        ロビーとゲームサーバーで1本の WebSocket を使う。切れたら、次に送るものが来たときにつなぎ直す
 *        （何も送らない間につなぎ直しを繰り返さない）。開くまでの間に届いたものは少しだけためておき、
 *        開いたらすぐ送る（使う側は開くのを待たずに ENet でつなぎ始めてよい）。
 *        試合中に ENet の返事が止まったら、使う側が Reopen で開き直しを頼む（TCP の送り直しの待ちで詰まった接続を捨てる。N3）。
 *        開き直すと RelayServer の UDP の口が変わるので、使う側は OpenCount が増えたら引っ越しで知らせる。
 *        Windows だけ（クライアントと LoadTestClient が使う）。
 */
namespace Relay
{
    class Bridge
    {
    public:
        struct Options
        {
            std::string host;    ///< 中継の入口の住所（EC2）。127.x なら手元の RelayServer（127.0.0.1:7810）へ TLS なしで直接
            std::string proxy;   ///< 空なら Windows の設定に従う。"host:port" ならそのプロキシだけを通す（試験用）
            std::function<void(const std::string&)> log;   ///< 状態が変わったときの1行（無くてもよい）
        };
        enum class State { Closed, Connecting, Open, Failed };
        /// @brief 開いた WebSocket が通った道（診断の画面に出す）
        enum class Route { None, WindowsSettings, Direct, NamedProxy };

        Bridge() : core(std::make_shared<Core>()) {}
        ~Bridge() { Stop(); }
        Bridge(const Bridge&) = delete;
        Bridge& operator=(const Bridge&) = delete;

        /// @brief つなぎ始める（別のスレッド。すぐ戻る）
        void Start(const Options& o)
        {
            if (core->running.exchange(true)) return;
            core->opt = o;
            core->RequestConnect();
            // スレッドは Core を持ったまま動く（Bridge が先に消えても壊れない）
            std::thread([c = core] { c->RunNet(); }).detach();
            std::thread([c = core] { c->RunUdp(); }).detach();
        }

        /// @brief 開くまで、または失敗するまで待つ。閉じていたら、つなぎ直しを頼んでから待つ
        bool WaitOpen(int timeoutMs)
        {
            if (core->state == State::Open) return true;
            core->RequestConnect();
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
            // 頼んだつなぎ直しが始まる前の Failed（前の試みの結果）を拾わないよう、試みの番号が進むのを待つ
            const uint32_t before = core->attempts.load();
            while (std::chrono::steady_clock::now() < until)
            {
                const State s = core->state;
                if (s == State::Open) return true;
                if (s == State::Failed && core->attempts.load() != before) return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return core->state == State::Open;
        }

        /// @brief serverPort（ロビー 7778・ゲームサーバー 7800〜）へ送るための 127.0.0.1 の口。ENet はここへつなぐ。失敗なら 0
        uint16_t LocalPortFor(uint16_t serverPort) { return core->LocalPortFor(serverPort); }

        State GetState() const { return core->state; }
        Route GetRoute() const { return core->route; }

        /// @brief WebSocket を開いた回数。増えたら RelayServer の UDP の口が変わったので、試合中なら引っ越しで知らせる（N3）
        uint32_t OpenCount() const { return core->opens.load(); }

        /// @brief 今の WebSocket を閉じて開き直す（N3）。試合中に ENet の返事が2秒止まったときに、使う側が頼む（Relay::ShouldReopen）
        ///        （TCP の送り直しの待ちで詰まった接続を捨て、待ちの伸びていない新しい接続にする）。
        ///        開いてから5秒以内なら何もしない（Relay::CanReopen）。開き直したら true
        bool Reopen() { return core->Reopen(); }
        std::string LastError() const { std::lock_guard<std::mutex> lock(core->mutex); return core->lastError; }

        /// @brief 止める。スレッドは自分の Core を持っているので、待たずに戻る（つなぎ途中の WinHTTP は止められない）
        void Stop()
        {
            if (!core->running.exchange(false)) return;
            core->wake.notify_all();
            std::lock_guard<std::mutex> lock(core->wsMutex);
            if (core->ws) { WinHttpCloseHandle(core->ws); core->ws = nullptr; }   // 受け取り待ちを終わらせる
        }

    private:
        struct LocalPort
        {
            SOCKET      sock = INVALID_SOCKET;
            uint16_t    localPort = 0;
            sockaddr_in client{};        ///< ENet の口（最後に送ってきた所。返事はここへ）
            bool        hasClient = false;
        };

        struct Core
        {
            Options opt;
            std::atomic<bool>     running{ false };
            std::atomic<State>    state{ State::Closed };
            std::atomic<uint32_t> attempts{ 0 };
            std::atomic<Route>    route{ Route::None };
            mutable std::mutex mutex;          ///< lastError・wantConnect
            std::string lastError;
            bool wantConnect = false;
            std::condition_variable wake;
            std::mutex wsMutex;                ///< ws の送りと閉じを分ける（受け取りは1つのスレッドだけ）
            HINTERNET ws = nullptr;
            std::deque<std::string> pending;   ///< 開くまでの間に届いたもの（wsMutex で守る。古いものから捨てる）
            static constexpr size_t MAX_PENDING = 32;
            std::mutex portMutex;
            std::map<uint16_t, LocalPort> ports;   ///< サーバーのポート → 手元の口
            std::atomic<uint32_t> opens{ 0 };                // WebSocket を開いた回数（N3）
            std::atomic<int64_t>  lastOpenMs{ -100000 };     // 最後に開いた・開き直しを始めた時刻（SteadyMs。開き直しの間隔に使う）

            ~Core()
            {
                for (auto& kv : ports) closesocket(kv.second.sock);
            }

            static int64_t SteadyMs()
            {
                return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            }

            /// @brief 頼まれた開き直し（使う側のスレッドから）。閉じると RunNet の受け取り待ちが終わり、
            ///        頼んだつなぎ直しがすぐ始まる（失敗の後の2秒の間は空けない）
            bool Reopen()
            {
                const int64_t now = SteadyMs();
                if (state != State::Open || !Relay::CanReopen(now, lastOpenMs)) return false;
                lastOpenMs = now;   // 同時にいくつ頼まれても、開き直しは1回
                Log("試合の返事が止まったので、中継を開き直します");
                {
                    std::lock_guard<std::mutex> lock(wsMutex);
                    if (ws) { WinHttpCloseHandle(ws); ws = nullptr; }
                }
                RequestConnect();
                return true;
            }

            void Log(const std::string& s) { if (opt.log) opt.log("[Relay] " + s); }
            void SetError(const std::string& e) { std::lock_guard<std::mutex> lock(mutex); lastError = e; }

            void RequestConnect()
            {
                { std::lock_guard<std::mutex> lock(mutex); wantConnect = true; }
                wake.notify_all();
            }

            uint16_t LocalPortFor(uint16_t serverPort)
            {
                std::lock_guard<std::mutex> lock(portMutex);
                auto it = ports.find(serverPort);
                if (it != ports.end()) return it->second.localPort;
                LocalPort p;
                p.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
                sockaddr_in a{};
                a.sin_family = AF_INET;
                a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                int len = sizeof(a);
                if (p.sock == INVALID_SOCKET || bind(p.sock, (const sockaddr*)&a, sizeof(a)) != 0
                    || getsockname(p.sock, (sockaddr*)&a, &len) != 0)
                {
                    if (p.sock != INVALID_SOCKET) closesocket(p.sock);
                    return 0;
                }
                // ENet の口がまだ無いときの「届かない」の知らせで、受け取りが失敗しないようにする
                BOOL reportReset = FALSE;
                DWORD bytes = 0;
                WSAIoctl(p.sock, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &reportReset, sizeof(reportReset), nullptr, 0, &bytes, nullptr, nullptr);
                p.localPort = ntohs(a.sin_port);
                ports[serverPort] = p;
                return p.localPort;
            }

            /// @brief WinHTTP の失敗を、画面とログに出せる言葉にする
            static std::string WinHttpError(DWORD e)
            {
                switch (e)
                {
                case ERROR_WINHTTP_NAME_NOT_RESOLVED:    return "中継の住所を引けません";
                case ERROR_WINHTTP_CANNOT_CONNECT:       return "中継（TCP 443）につながりません";
                case ERROR_WINHTTP_TIMEOUT:              return "中継の返事がありません（時間切れ）";
                case ERROR_WINHTTP_SECURE_FAILURE:       return "中継の証明書を確かめられません";
                case ERROR_WINHTTP_CONNECTION_ERROR:     return "中継との接続が切れました";
                case ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR:
                case ERROR_WINHTTP_BAD_AUTO_PROXY_SCRIPT:
                case ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT: return "プロキシの自動設定を読めません";
                default:                                 return "中継につながりません（WinHTTP " + std::to_string(e) + "）";
                }
            }

            /// @brief 証明書の確認で落ちたわけ（WinHTTP の SECURE_FAILURE の旗）を言葉にする
            static std::string CertError(DWORD flags)
            {
                if (flags & WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CA)
                    return "中継の証明書を信じられません（回線のプロキシが暗号を開いて検査しているかもしれません）";
                if (flags & WINHTTP_CALLBACK_STATUS_FLAG_CERT_DATE_INVALID) return "中継の証明書の期限が合いません（PC の時計を確かめてください）";
                if (flags & WINHTTP_CALLBACK_STATUS_FLAG_CERT_CN_INVALID)   return "中継の証明書の宛先が違います";
                return "中継の証明書を確かめられません";
            }

            /// @brief 証明書の確認で落ちたときの旗を、要求の印（CONTEXT_VALUE）が指す所へ書く（同期の呼び出しの中で来る）
            static void CALLBACK OnSecureFailure(HINTERNET, DWORD_PTR context, DWORD status, LPVOID info, DWORD length)
            {
                if (status == WINHTTP_CALLBACK_STATUS_SECURE_FAILURE && context && info && length >= sizeof(DWORD))
                    *(DWORD*)context = *(const DWORD*)info;
            }

            static std::string StatusText(DWORD status)
            {
                switch (status)
                {
                case 400: return "中継に断られました（形が違う。ゲームが古いかもしれません）";
                case 404: return "中継の入口が見つかりません";
                case 429: return "同じ回線からの中継が多すぎます";
                case 502: case 503: return "中継が混んでいるか、止まっています";
                default:  return "中継に断られました（HTTP " + std::to_string(status) + "）";
                }
            }

            /// @brief WebSocket を開く。direct＝プロキシを通さない。失敗なら nullptr と err
            HINTERNET Connect(HINTERNET& session, HINTERNET& connection, bool direct, std::string& err)
            {
                const bool local = opt.host.rfind("127.", 0) == 0;
                const std::wstring host(opt.host.begin(), opt.host.end());
                if (!session)
                {
                    const wchar_t* agent = L"FAIR ARENA relay";
                    if (direct)
                        session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
                    else if (!opt.proxy.empty())
                    {
                        const std::wstring proxy(opt.proxy.begin(), opt.proxy.end());
                        session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy.c_str(), WINHTTP_NO_PROXY_BYPASS, 0);
                    }
                    else
                    {
                        // Windows の設定・自動検出（WPAD）・自動設定（PAC）に従う（Windows 8.1 から）。無ければ WinHTTP の設定
                        session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
                        if (!session) session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
                    }
                    if (!session) { err = WinHttpError(GetLastError()); return nullptr; }
                    // 証明書の確認で落ちたわけを受け取る（このあと作る接続・要求に引き継がれる）
                    WinHttpSetStatusCallback(session, OnSecureFailure, WINHTTP_CALLBACK_FLAG_SECURE_FAILURE, 0);
                }
                if (!connection)
                {
                    connection = WinHttpConnect(session, host.c_str(), local ? Relay::LOCAL_PORT : INTERNET_DEFAULT_HTTPS_PORT, 0);
                    if (!connection) { err = WinHttpError(GetLastError()); return nullptr; }
                }
                HINTERNET req = WinHttpOpenRequest(connection, L"GET", L"/relay", nullptr, WINHTTP_NO_REFERER,
                    WINHTTP_DEFAULT_ACCEPT_TYPES, local ? 0 : WINHTTP_FLAG_SECURE);
                if (!req) { err = WinHttpError(GetLastError()); return nullptr; }
                WinHttpSetTimeouts(req, 5000, 5000, 5000, 5000);
                WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0);
                const std::wstring protoHeader = L"Sec-WebSocket-Protocol: " + std::wstring(SUBPROTOCOL, SUBPROTOCOL + std::strlen(SUBPROTOCOL));
                WinHttpAddRequestHeaders(req, protoHeader.c_str(), (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);
                DWORD secureFlags = 0;
                DWORD_PTR context = (DWORD_PTR)&secureFlags;
                WinHttpSetOption(req, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context));

                HINTERNET result = nullptr;
                for (int round = 0; round < 3 && !result && err.empty(); ++round)
                {
                    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
                        || !WinHttpReceiveResponse(req, nullptr))
                    {
                        const DWORD e = GetLastError();
                        err = e == ERROR_WINHTTP_SECURE_FAILURE ? CertError(secureFlags) : WinHttpError(e);
                        break;
                    }
                    DWORD status = 0, size = sizeof(status);
                    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &size, WINHTTP_NO_HEADER_INDEX);
                    if (status == HTTP_STATUS_PROXY_AUTH_REQ)
                    {
                        // プロキシの認証。統合認証（Negotiate・NTLM）だけ、ログオン中のユーザーで答える
                        DWORD schemes = 0, first = 0, target = 0;
                        DWORD pick = 0;
                        if (WinHttpQueryAuthSchemes(req, &schemes, &first, &target))
                            pick = (schemes & WINHTTP_AUTH_SCHEME_NEGOTIATE) ? WINHTTP_AUTH_SCHEME_NEGOTIATE
                            : (schemes & WINHTTP_AUTH_SCHEME_NTLM) ? WINHTTP_AUTH_SCHEME_NTLM : 0;
                        DWORD policy = WINHTTP_AUTOLOGON_SECURITY_LEVEL_LOW;
                        if (pick && round == 0
                            && WinHttpSetOption(req, WINHTTP_OPTION_AUTOLOGON_POLICY, &policy, sizeof(policy))
                            && WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_PROXY, pick, nullptr, nullptr, nullptr))
                            continue;
                        err = "プロキシの認証が要ります（ID とパスワードを打つ形には対応していません）";
                        break;
                    }
                    if (status != HTTP_STATUS_SWITCH_PROTOCOLS) { err = StatusText(status); break; }
                    // 副プロトコルが返ってこなければ、この形を知らない相手
                    wchar_t proto[64] = {};
                    DWORD protoSize = sizeof(proto);
                    const std::wstring want(SUBPROTOCOL, SUBPROTOCOL + std::strlen(SUBPROTOCOL));
                    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, L"Sec-WebSocket-Protocol", proto, &protoSize, WINHTTP_NO_HEADER_INDEX)
                        || want != proto)
                    {
                        err = "中継の形が合いません";
                        break;
                    }
                    result = WinHttpWebSocketCompleteUpgrade(req, 0);
                    if (!result) err = WinHttpError(GetLastError());
                }
                if (result)
                {
                    // 印は secureFlags（この関数の中の変数）を指している。WebSocket に引き継がせない
                    DWORD_PTR none = 0;
                    WinHttpSetOption(result, WINHTTP_OPTION_CONTEXT_VALUE, &none, sizeof(none));
                }
                WinHttpCloseHandle(req);
                return result;
            }

            /// @brief つなぐ・受け取る（スレッド）。切れたら、つなぎ直しを頼まれるまで待つ
            void RunNet()
            {
                HINTERNET session = nullptr, connection = nullptr;               // Windows の設定（または --proxy）の道
                HINTERNET directSession = nullptr, directConnection = nullptr;   // プロキシを通さない道
                // 手元の RelayServer へは、--proxy が無ければいつも直接（回線のプロキシは 127.0.0.1 へ届かない）
                const bool localDirect = opt.host.rfind("127.", 0) == 0 && opt.proxy.empty();
                bool fellBack = false;   // Windows の設定の道で開けず、直接で開けた（つなぎ直しも直接で）
                auto lastFail = std::chrono::steady_clock::now() - std::chrono::seconds(10);
                std::vector<char> buf(4096);
                std::string msg;
                while (running)
                {
                    {
                        std::unique_lock<std::mutex> lock(mutex);
                        wake.wait(lock, [&] { return wantConnect || !running; });
                        wantConnect = false;
                    }
                    if (!running) break;
                    // 失敗のすぐ後は、2秒あけてから試す（届かない回線で試し続けない）
                    while (running && std::chrono::steady_clock::now() - lastFail < std::chrono::seconds(2))
                        std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    if (!running) break;

                    state = State::Connecting;
                    std::string err;
                    const auto t0 = std::chrono::steady_clock::now();
                    const bool direct = localDirect || fellBack;
                    HINTERNET h = direct ? Connect(directSession, directConnection, true, err) :
                        Connect(session, connection, false, err);
                    if (!h && fellBack)
                        fellBack = false;   // 直接でも開けなくなった。次は Windows の設定の道から（回線が変わったかもしれない）
                    else if (!h && !direct && opt.proxy.empty())
                    {
                        // Windows の設定の道（学校・会社の WPAD のプロキシなど）で開けなければ、プロキシを通さずにも試す
                        std::string directErr;
                        h = Connect(directSession, directConnection, true, directErr);
                        if (h)
                        {
                            Log("Windows の設定の道で開けないため、プロキシを通さずにつなぎました：" + err);
                            fellBack = true;
                            err.clear();
                        }
                        else if (directErr != err)
                            err += "／直接でも：" + directErr;
                    }
                    ++attempts;
                    if (!h)
                    {
                        SetError(err);
                        lastFail = std::chrono::steady_clock::now();
                        state = State::Failed;
                        Log("つながりません：" + err);
                        // ためたものは捨てる。次に開けるのは早くても2秒後で、それまでに ENet が送り直している。
                        // 長く切れた後に古いものをまとめて送ると、つなぎ直しで捨てた古い接続の申し込みにサーバーが返事をして、
                        // 同じ番号で作り直した新しい接続が潰される（ENet は connectID の違う返事で接続を切る）
                        {
                            std::lock_guard<std::mutex> lock(wsMutex);
                            pending.clear();
                        }
                        continue;
                    }
                    {
                        std::lock_guard<std::mutex> lock(wsMutex);
                        if (!running) { WinHttpCloseHandle(h); break; }
                        ws = h;
                        // 開くまでの間に届いたものを、届いた順に送る
                        for (const std::string& m : pending)
                            WinHttpWebSocketSend(ws, WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, (PVOID)m.data(), (DWORD)m.size());
                        pending.clear();
                    }
                    SetError("");
                    route = !opt.proxy.empty() ? Route::NamedProxy : (localDirect || fellBack) ? Route::Direct : Route::WindowsSettings;
                    lastOpenMs = SteadyMs();
                    state = State::Open;
                    ++opens;
                    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
                    const std::string routeText = !opt.proxy.empty() ? "プロキシ " + opt.proxy
                        : (localDirect || fellBack) ? std::string("直接") : std::string("Windows の設定の道");
                    Log("中継につながりました（" + std::to_string(ms) + "ms、" + routeText + "）");

                    // 受け取ったものを、ポートに合う口から ENet へ返す
                    msg.clear();
                    for (;;)
                    {
                        DWORD got = 0;
                        WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
                        if (WinHttpWebSocketReceive(h, buf.data(), (DWORD)buf.size(), &got, &type) != NO_ERROR) break;
                        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) break;
                        if (type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE)
                        {
                            msg.append(buf.data(), got);
                            if (msg.size() > Relay::MAX_MESSAGE) break;   // 大きすぎる。形がおかしい
                            continue;
                        }
                        if (type != WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) { msg.clear(); continue; }
                        msg.append(buf.data(), got);
                        uint16_t port = 0;
                        const char* data = nullptr;
                        size_t size = 0;
                        if (Relay::Unpack(msg, port, data, size))
                        {
                            std::lock_guard<std::mutex> lock(portMutex);
                            auto it = ports.find(port);
                            if (it != ports.end() && it->second.hasClient)
                                sendto(it->second.sock, data, (int)size, 0, (const sockaddr*)&it->second.client, sizeof(it->second.client));
                        }
                        msg.clear();
                    }
                    {
                        std::lock_guard<std::mutex> lock(wsMutex);
                        if (ws) { WinHttpCloseHandle(ws); ws = nullptr; }
                    }
                    if (!running) break;
                    state = State::Closed;
                    SetError("中継が切れました");
                    Log("中継が切れました（次に送るときにつなぎ直します）");
                }
                if (connection) WinHttpCloseHandle(connection);
                if (session) WinHttpCloseHandle(session);
                if (directConnection) WinHttpCloseHandle(directConnection);
                if (directSession) WinHttpCloseHandle(directSession);
            }

            /// @brief ENet が手元の口へ送ったものを、WebSocket で中継へ運ぶ（スレッド）
            void RunUdp()
            {
                std::vector<char> buf(Relay::MAX_DATAGRAM + 1);
                while (running)
                {
                    fd_set fds;
                    FD_ZERO(&fds);
                    std::vector<std::pair<uint16_t, SOCKET>> list;
                    {
                        std::lock_guard<std::mutex> lock(portMutex);
                        for (auto& kv : ports) { FD_SET(kv.second.sock, &fds); list.emplace_back(kv.first, kv.second.sock); }
                    }
                    if (list.empty()) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
                    timeval tv{ 0, 100000 };   // 新しい口と、止める合図を見るため 0.1 秒ごとに起きる
                    if (select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
                    for (const auto& [serverPort, sock] : list)
                    {
                        if (!FD_ISSET(sock, &fds)) continue;
                        sockaddr_in from{};
                        int fromLen = sizeof(from);
                        const int n = recvfrom(sock, buf.data(), (int)buf.size(), 0, (sockaddr*)&from, &fromLen);
                        if (n <= 0 || n > (int)Relay::MAX_DATAGRAM) continue;
                        {
                            std::lock_guard<std::mutex> lock(portMutex);
                            LocalPort& p = ports[serverPort];
                            p.client = from;
                            p.hasClient = true;
                        }
                        const std::string msg = Relay::Pack(serverPort, buf.data(), (size_t)n);
                        bool open = false;
                        {
                            std::lock_guard<std::mutex> lock(wsMutex);
                            open = (ws != nullptr);
                            if (open)
                                WinHttpWebSocketSend(ws, WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, (PVOID)msg.data(), (DWORD)msg.size());
                            else
                            {
                                // 開くまでの間は、新しいものを少しだけためておく（開いたらすぐ送る。ENet の送り直しを待たない）
                                if (pending.size() >= MAX_PENDING) pending.pop_front();
                                pending.push_back(msg);
                            }
                        }
                        if (!open) RequestConnect();
                    }
                }
            }
        };

        std::shared_ptr<Core> core;
    };
}
#endif