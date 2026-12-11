/**
 * @file PlayerApiClient.cpp
 * @brief PlayerApiClient の実装（B2b）。
 */
#include "Network/PlayerApiClient.h"
#include <Windows.h>
#include <winhttp.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#pragma comment(lib, "winhttp.lib")

namespace
{
    constexpr size_t MAX_BODY = 8 * 1024 * 1024;   ///< 返事の本文はこれより長く読まない（JSON は数百バイト、リプレイは 1MB ほど。R3b）

    /// @brief 証明書の確認で落ちたときの旗を、要求の印（CONTEXT_VALUE）が指す所へ書く（同期の呼び出しの中で来る。RelayBridge.h と同じ）
    void CALLBACK OnSecureFailure(HINTERNET, DWORD_PTR context, DWORD status, LPVOID info, DWORD length)
    {
        if (status == WINHTTP_CALLBACK_STATUS_SECURE_FAILURE && context && info && length >= sizeof(DWORD))
            *(DWORD*)context = *(const DWORD*)info;
    }

    /// @brief この失敗なら、要求はサーバーに届いていない（プロキシを通さずに送り直してよい）
    bool NotSentYet(DWORD e)
    {
        switch (e)
        {
        case ERROR_WINHTTP_CANNOT_CONNECT:
        case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        case ERROR_WINHTTP_SECURE_FAILURE:
        case ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR:
        case ERROR_WINHTTP_BAD_AUTO_PROXY_SCRIPT:
        case ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT:
            return true;
        default:
            return false;
        }
    }

    /// @brief ASCII だけの文字列（住所・道・トークン）を WinHTTP に渡す形にする
    std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }
}

struct PlayerApiClient::Core
{
    struct Request
    {
        uint32_t id = 0;
        std::string method, path, body, token;
    };

    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Request> requests;
    std::deque<Response> responses;
    std::atomic<bool> running{ false };
    std::atomic<uint32_t> nextId{ 0 };
    std::wstring host;
    INTERNET_PORT port = 0;
    bool local = false;   ///< 手元のランクサーバー。HTTP で、回線のプロキシは 127.0.0.1 へ届かないのでいつも直接

    /// @brief 1回送る。direct＝プロキシを通さない。届かなかったら status 0 と winError
    Response Perform(HINTERNET& session, HINTERNET& connection, bool direct, const Request& r)
    {
        Response res;
        res.id = r.id;
        if (!session)
        {
            const wchar_t* agent = L"FAIR ARENA account";
            if (direct)
                session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            else
            {
                // Windows の設定・自動検出（WPAD）・自動設定（PAC）に従う。無ければ WinHTTP の設定
                session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
                if (!session) session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            }
            if (!session) { res.winError = GetLastError(); return res; }
            WinHttpSetStatusCallback(session, OnSecureFailure, WINHTTP_CALLBACK_FLAG_SECURE_FAILURE, 0);
        }
        if (!connection)
        {
            connection = WinHttpConnect(session, host.c_str(), port, 0);
            if (!connection) { res.winError = GetLastError(); return res; }
        }
        HINTERNET req = WinHttpOpenRequest(connection, Widen(r.method).c_str(), Widen(r.path).c_str(), nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, local ? 0 : WINHTTP_FLAG_SECURE);
        if (!req) { res.winError = GetLastError(); return res; }
        // 名前の引き・接続は5秒、送る・受け取るは10秒で打ち切る（ランク設計 v8 の13節）
        WinHttpSetTimeouts(req, 5000, 5000, 10000, 10000);
        DWORD secureFlags = 0;
        DWORD_PTR context = (DWORD_PTR)&secureFlags;
        WinHttpSetOption(req, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context));

        std::wstring headers;
        if (!r.body.empty()) headers += L"Content-Type: application/json\r\n";
        if (!r.token.empty()) headers += L"Authorization: Bearer " + Widen(r.token) + L"\r\n";
        const BOOL sent = WinHttpSendRequest(req,
            headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(), headers.empty() ? 0 : (DWORD)-1L,
            r.body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)r.body.data(), (DWORD)r.body.size(), (DWORD)r.body.size(), 0);
        if (sent && WinHttpReceiveResponse(req, nullptr))
        {
            DWORD status = 0, size = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                &status, &size, WINHTTP_NO_HEADER_INDEX);
            for (;;)
            {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
                std::string chunk(avail, '\0');
                DWORD got = 0;
                if (!WinHttpReadData(req, chunk.data(), avail, &got) || got == 0) break;
                if (res.body.size() < MAX_BODY) res.body.append(chunk.data(), (std::min)((size_t)got, MAX_BODY - res.body.size()));
            }
            res.status = (int)status;
        }
        else
        {
            res.winError = GetLastError();
            res.certFlags = secureFlags;
        }
        // 印はこの関数の変数を指している。閉じる前に外す
        DWORD_PTR none = 0;
        WinHttpSetOption(req, WINHTTP_OPTION_CONTEXT_VALUE, &none, sizeof(none));
        WinHttpCloseHandle(req);
        return res;
    }

    /// @brief 係のスレッド。頼まれた順に1つずつ送る
    void Run()
    {
        HINTERNET session = nullptr, connection = nullptr;               // Windows の設定の道
        HINTERNET directSession = nullptr, directConnection = nullptr;   // プロキシを通さない道
        bool fellBack = false;   // Windows の設定の道で届かず、直接で届いた（次からも直接で）
        while (running)
        {
            Request r;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [&] { return !requests.empty() || !running; });
                if (!running) break;
                r = std::move(requests.front());
                requests.pop_front();
            }
            const bool direct = local || fellBack;
            Response res = direct ? Perform(directSession, directConnection, true, r) : Perform(session, connection, false, r);
            if (fellBack && res.status == 0)
                fellBack = false;   // 直接でも届かなくなった。次は Windows の設定の道から（回線が変わったかもしれない）
            else if (!direct && ((res.status == 0 && NotSentYet(res.winError)) || res.status == 407))
            {
                // Windows の設定の道（学校・会社のプロキシなど）で届かなければ、プロキシを通さずにも試す（中継と同じ）
                Response again = Perform(directSession, directConnection, true, r);
                if (again.status != 0)
                {
                    fellBack = true;
                    res = std::move(again);
                }
            }
            std::lock_guard<std::mutex> lock(mutex);
            responses.push_back(std::move(res));
        }
        for (HINTERNET h : { connection, session, directConnection, directSession })
            if (h) WinHttpCloseHandle(h);
    }
};

PlayerApiClient& PlayerApiClient::Get()
{
    static PlayerApiClient instance;
    return instance;
}

void PlayerApiClient::Start(const std::string& serverIp)
{
    if (core) return;
    core = std::make_shared<Core>();
    core->local = IsLocal(serverIp);
    core->host = core->local ? L"127.0.0.1" : Widen(serverIp);
    core->port = core->local ? (INTERNET_PORT)LOCAL_PORT : (INTERNET_PORT)INTERNET_DEFAULT_HTTPS_PORT;
    core->running = true;
    // スレッドは Core を持ったまま動く（終了のときに、途中の通信を待たない）
    std::thread([c = core] { c->Run(); }).detach();
}

uint32_t PlayerApiClient::Send(const std::string& method, const std::string& path, const std::string& jsonBody, const std::string& token)
{
    if (!core) return 0;
    Core::Request r;
    r.id = ++core->nextId;
    r.method = method;
    r.path = path;
    r.body = jsonBody;
    r.token = token;
    const uint32_t id = r.id;
    {
        std::lock_guard<std::mutex> lock(core->mutex);
        core->requests.push_back(std::move(r));
    }
    core->wake.notify_one();
    return id;
}

bool PlayerApiClient::Poll(Response& out)
{
    if (!core) return false;
    std::lock_guard<std::mutex> lock(core->mutex);
    if (core->responses.empty()) return false;
    out = std::move(core->responses.front());
    core->responses.pop_front();
    return true;
}

void PlayerApiClient::Stop()
{
    if (!core) return;
    core->running = false;
    core->wake.notify_all();
}