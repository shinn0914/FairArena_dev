/**
 * @file HttpApi.cpp
 * @brief 管理ページの API の道。
 */
#include "HttpApi.h"
#include "Schema.h"
#include "httplib.h"
#include "nlohmann/json.hpp"
#include <chrono>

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

    // 全部の返事に付ける頭：残さない・型を推測させない・ほかのページの枠に入れさせない
    svr.set_default_headers({
        { "Cache-Control", "no-store" },
        { "X-Content-Type-Options", "nosniff" },
        { "X-Frame-Options", "DENY" },
        { "Referrer-Policy", "no-referrer" },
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

    // ランクサーバー自身の状態（ログイン不要。nginx とデプロイの確かめに使う）
    svr.Get(std::string(PREFIX) + "/health", [c](const httplib::Request&, httplib::Response& res) {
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
}