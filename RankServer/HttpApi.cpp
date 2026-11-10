/**
 * @file HttpApi.cpp
 * @brief 管理ページの API の道。
 */
#include "HttpApi.h"
#include "AdminAuth.h"
#include "Schema.h"
#include "httplib.h"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>

using json = nlohmann::json;

int64_t NowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

namespace
{
    /// @brief JSON を返す
    void SendJson(httplib::Response& res, int status, const json& body)
    {
        res.status = status;
        res.set_content(body.dump(), "application/json; charset=utf-8");
    }

    /// @brief JSON の中の文字の値。無い・文字でなければ空（型の違う値で例外にしない）
    std::string GetStr(const json& j, const char* key)
    {
        const auto it = j.find(key);
        return (it != j.end() && it->is_string()) ? it->get<std::string>() : std::string();
    }

    /// @brief 要求した人の IP。nginx が X-Real-IP に入れて渡す（ランクサーバーは 127.0.0.1 でだけ待ち受けるので、
    ///        この頭を付けられるのは nginx だけ）。nginx を通らない手元の開発では、つないできた住所
    std::string ClientIp(const httplib::Request& req)
    {
        const std::string ip = req.get_header_value("X-Real-IP");
        return ip.empty() ? req.remote_addr : ip;
    }

    /// @brief Cookie の頭から、ログインの Cookie の値を取り出す
    std::string SessionCookie(const httplib::Request& req)
    {
        const std::string all = req.get_header_value("Cookie");
        const std::string key = std::string(AdminAuth::COOKIE_NAME) + "=";
        size_t pos = 0;
        while (pos < all.size())
        {
            while (pos < all.size() && (all[pos] == ' ' || all[pos] == ';')) ++pos;
            size_t end = all.find(';', pos);
            if (end == std::string::npos) end = all.size();
            if (all.compare(pos, key.size(), key) == 0) return all.substr(pos + key.size(), end - pos - key.size());
            pos = end;
        }
        return std::string();
    }

    /// @brief ログインの Cookie の頭。maxAgeSec が 0 なら消す
    std::string CookieHeader(const std::string& value, int maxAgeSec)
    {
        return std::string(AdminAuth::COOKIE_NAME) + "=" + value + "; Path=/admin; Max-Age=" + std::to_string(maxAgeSec) +
            "; HttpOnly; Secure; SameSite=Strict";
    }

    /// @brief 本文が JSON か（ほかのサイトのフォームから送らせない）
    bool IsJson(const httplib::Request& req)
    {
        return req.get_header_value("Content-Type").rfind("application/json", 0) == 0;
    }

    /**
     * @brief ログインしている管理者を確かめる。Cookie（ログインした機器と同じ機器からのときだけ）か、
     *        専用の道具のトークン（Authorization: Bearer）
     */
    std::optional<AdminAuth::Auth> Authenticate(const HttpApi::Context& c, const httplib::Request& req, int64_t now)
    {
        Db& rd = c.reader->Get();
        const std::string cookie = SessionCookie(req);
        if (!cookie.empty())
        {
            auto a = AdminAuth::BySession(rd, cookie, now);
            if (!a) return std::nullopt;
            if (!c.devNoCert)
            {
                const auto dev = AdminAuth::ActiveDevice(rd, req.get_header_value(HttpApi::FINGERPRINT_HEADER));
                if (!dev || *dev != a->deviceId) return std::nullopt;   // Cookie を別の機器へ持ち出しても使えない
            }
            return a;
        }
        const std::string authz = req.get_header_value("Authorization");
        const std::string bearer = "Bearer ";
        if (authz.rfind(bearer, 0) == 0) return AdminAuth::ByToken(rd, authz.substr(bearer.size()), now);
        return std::nullopt;
    }
}

bool HttpApi::RequireLogin(const Context& ctx, const httplib::Request& req, httplib::Response& res)
{
    if (Authenticate(ctx, req, NowMs())) return true;
    SendJson(res, 401, { { "error", "unauthorized" } });
    return false;
}

void HttpApi::Configure(httplib::Server& svr, int threads)
{
    // 受け取る本文は小さい物だけ（ログインの JSON など）。大きな物は読む前に断る
    svr.set_payload_max_length(16 * 1024);
    svr.set_read_timeout(5, 0);
    svr.set_write_timeout(5, 0);
    svr.set_keep_alive_max_count(20);
    svr.set_keep_alive_timeout(5);
    svr.new_task_queue = [threads] { return new httplib::ThreadPool((size_t)threads); };

    // 全部の返事に付ける頭：残さない・型を推測させない・ほかのページの枠に入れさせない・
    // 自分のサーバーの JavaScript とスタイルだけを使わせる（CSP）
    svr.set_default_headers({
        { "Cache-Control", "no-store" },
        { "X-Content-Type-Options", "nosniff" },
        { "X-Frame-Options", "DENY" },
        { "Referrer-Policy", "no-referrer" },
        { "Content-Security-Policy", "default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
                                     "connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'" },
        });

    // 道が無い・中で失敗した、も JSON で返す（中身の手がかりは出さない）
    svr.set_error_handler([](const httplib::Request&, httplib::Response& res) {
        if (res.body.empty())
            SendJson(res, res.status, { { "error", res.status == 404 ? "not_found" : "error" } });
        });
    svr.set_exception_handler([](const httplib::Request&, httplib::Response& res, std::exception_ptr) {
        SendJson(res, 500, { { "error", "internal" } });
        });
}

void HttpApi::Register(httplib::Server& svr, const Context& ctx)
{
    const Context* c = &ctx;
    const std::string api = PREFIX;

    // 1枚目の守り：/admin の下は全部（ページのファイルも）、登録済みの機器からだけ。/health はデプロイの確かめ用に外す
    svr.set_pre_routing_handler([c, api](const httplib::Request& req, httplib::Response& res) {
        if (req.path.rfind("/admin", 0) != 0 || req.path == api + "/health" || c->devNoCert)
            return httplib::Server::HandlerResponse::Unhandled;
        if (!AdminAuth::ActiveDevice(c->reader->Get(), req.get_header_value(FINGERPRINT_HEADER)))
        {
            SendJson(res, 403, { { "error", "no_device" } });
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
        });

    // ランクサーバー自身の状態（ログイン不要。nginx とデプロイの確かめに使う）
    svr.Get(api + "/health", [c](const httplib::Request&, httplib::Response& res) {
        int schema = 0;
        bool dbOk = true;
        try { schema = Schema::Version(c->reader->Get()); }
        catch (const DbError&) { dbOk = false; }
        SendJson(res, dbOk ? 200 : 503, {
            { "ok", dbOk },
            { "schema", schema },
            { "version", c->version },
            { "uptime_ms", NowMs() - c->startedMs },
            });
        });

    // ログイン：管理者名・パスワード・TOTP の6桁。通ったら Cookie を渡す（どれが違ったかは返さない）
    svr.Post(api + "/login", [c](const httplib::Request& req, httplib::Response& res) {
        if (!IsJson(req)) { SendJson(res, 415, { { "error", "json_only" } }); return; }
        const json j = json::parse(req.body, nullptr, false);
        if (j.is_discarded() || !j.is_object()) { SendJson(res, 400, { { "error", "bad_request" } }); return; }

        AdminAuth::LoginRequest lr;
        lr.name = GetStr(j, "name");
        lr.password = GetStr(j, "password");
        lr.code = GetStr(j, "code");
        lr.fingerprint = req.get_header_value(FINGERPRINT_HEADER);
        lr.ip = ClientIp(req);
        lr.devNoCert = c->devNoCert;
        const auto r = AdminAuth::Login(*c->worker, *c->reader, lr, NowMs());
        switch (r.status)
        {
        case AdminAuth::LoginStatus::Ok:
            res.set_header("Set-Cookie", CookieHeader(r.cookieValue, (int)(AdminAuth::SESSION_MS / 1000)));
            SendJson(res, 200, { { "ok", true }, { "name", r.adminName } });
            break;
        case AdminAuth::LoginStatus::Locked:     SendJson(res, 429, { { "error", "locked" } }); break;
        case AdminAuth::LoginStatus::Busy:       SendJson(res, 503, { { "error", "busy" } }); break;
        case AdminAuth::LoginStatus::NoDevice:   SendJson(res, 403, { { "error", "no_device" } }); break;
        case AdminAuth::LoginStatus::BadRequest: SendJson(res, 400, { { "error", "bad_request" } }); break;
        default:                                 SendJson(res, 401, { { "error", "login_failed" } }); break;
        }
        });

    // ログアウト：サーバー側の記録も消し、ブラウザの Cookie も消させる
    svr.Post(api + "/logout", [c](const httplib::Request& req, httplib::Response& res) {
        if (!IsJson(req)) { SendJson(res, 415, { { "error", "json_only" } }); return; }
        AdminAuth::Logout(*c->worker, SessionCookie(req));
        res.set_header("Set-Cookie", CookieHeader("", 0));
        SendJson(res, 200, { { "ok", true } });
        });

    // ログインしている管理者と、前回のログイン・その後の失敗の数（入られたことに気づくため）
    svr.Get(api + "/me", [c](const httplib::Request& req, httplib::Response& res) {
        const int64_t now = NowMs();
        const auto a = Authenticate(*c, req, now);
        if (!a) { SendJson(res, 401, { { "error", "unauthorized" } }); return; }
        const auto prev = AdminAuth::PreviousLogin(c->reader->Get(), a->adminName, a->viaToken ? now : a->createdAt);
        json p = nullptr;
        if (prev.ts > 0) p = { { "ts", prev.ts }, { "ip", prev.ip }, { "device", prev.device } };
        SendJson(res, 200, {
            { "name", a->adminName },
            { "via", a->viaToken ? "token" : "cookie" },
            { "previous_login", p },
            { "failures_since", prev.failuresSince },
            });
        });

    // ログインの記録（新しい順）
    svr.Get(api + "/logins", [c](const httplib::Request& req, httplib::Response& res) {
        if (!Authenticate(*c, req, NowMs())) { SendJson(res, 401, { { "error", "unauthorized" } }); return; }
        int limit = 50;
        if (req.has_param("limit")) limit = std::clamp(std::atoi(req.get_param_value("limit").c_str()), 1, 200);
        json rows = json::array();
        for (const auto& r : AdminAuth::RecentLogins(c->reader->Get(), limit))
            rows.push_back({ { "ts", r.ts }, { "name", r.name }, { "result", r.result }, { "device", r.device }, { "ip", r.ip } });
        SendJson(res, 200, { { "logins", rows } });
        });

    // 管理ページのファイル（index.html・app.js・app.css）。/admin は /admin/ へ
    if (!c->webDir.empty())
    {
        svr.set_mount_point("/admin", c->webDir);
        svr.Get("/admin", [](const httplib::Request&, httplib::Response& res) { res.set_redirect("/admin/"); });
    }
}