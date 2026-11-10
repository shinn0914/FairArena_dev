#include "HttpApi.h"
#include "Schema.h"
#include "TestDb.h"
#include "httplib.h"
#include "nlohmann/json.hpp"
#include "../GameServerTests/TestCheck.h"
#include <thread>

/**
 * @file HttpTests.cpp
 * @brief 管理ページの API の受け口の自己試験。空いているポートで本当に待ち受け、HTTP でつなぐ。
 */
namespace HttpTest
{
    using Test::Result;
    using Test::Check;
    using json = nlohmann::json;

    void TestHealthAndGuards(Result& r)
    {
        const std::string path = TestDb::NewPath("http");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            DbReader reader(path);

            HttpApi::Context ctx;
            ctx.reader = &reader;
            ctx.startedMs = NowMs();
            ctx.version = "test";
            ctx.devNoCert = true;   // ここでは受け口の土台だけを見る（機器の確かめは AdminTests で見る）

            httplib::Server svr;
            HttpApi::Configure(svr, 2);
            HttpApi::Register(svr, ctx);
            // 本文の大きさの上限を確かめるための、試験だけの POST の道（httplib は道が無いと本文を読まずに 404 を返すため）
            svr.Post("/test/echo", [](const httplib::Request& req, httplib::Response& res) {
                res.set_content(std::to_string(req.body.size()), "text/plain");
                });
            const int port = svr.bind_to_any_port("127.0.0.1");
            Check(r, port > 0, "http: 127.0.0.1 の空いているポートで待ち受けられる");
            std::thread th([&] { svr.listen_after_bind(); });
            svr.wait_until_ready();

            httplib::Client cli("127.0.0.1", port);
            cli.set_connection_timeout(2, 0);
            cli.set_read_timeout(2, 0);

            auto res = cli.Get("/admin/api/v1/health");
            bool okBody = false;
            if (res && res->status == 200)
            {
                const json j = json::parse(res->body, nullptr, false);
                okBody = !j.is_discarded() && j.value("ok", false) && j.value("schema", 0) == Schema::CURRENT &&
                    j.value("version", std::string()) == "test";
            }
            Check(r, okBody, "http: /health が 200 と、DB の版・ランクサーバーの版を JSON で返す");
            Check(r, res && res->get_header_value("Cache-Control") == "no-store" &&
                res->get_header_value("X-Content-Type-Options") == "nosniff" &&
                res->get_header_value("X-Frame-Options") == "DENY",
                "http: 返事に no-store・nosniff・DENY の頭が付く");

            auto nf = cli.Get("/admin/api/v1/nothing");
            Check(r, nf && nf->status == 404 && nf->body.find("not_found") != std::string::npos,
                "http: 無い道は 404 を JSON で返す（中身の手がかりは出さない）");

            // 変数の名前に small は使えない（Windows のヘッダーが char の別名として定義している）
            auto fits = cli.Post("/test/echo", std::string(1000, 'x'), "application/json");
            Check(r, fits && fits->status == 200 && fits->body == "1000", "http: 16KB 以下の本文は受け取れる");
            const std::string big(64 * 1024, 'x');
            auto tooBig = cli.Post("/test/echo", big, "application/json");
            Check(r, tooBig && tooBig->status == 413, "http: 16KB を超える本文は 413 で断る");

            svr.stop();
            th.join();
            reader.CloseThisThread();
        }
        TestDb::Remove(path);
    }
}

void RunHttpTests(Test::Result& r)
{
    HttpTest::TestHealthAndGuards(r);
}