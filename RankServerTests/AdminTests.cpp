#include "AdminAuth.h"
#include "HttpApi.h"
#include "Schema.h"
#include "TestDb.h"
#include "httplib.h"
#include "nlohmann/json.hpp"
#include "../GameServerTests/TestCheck.h"
#include <filesystem>
#include <fstream>
#include <thread>

/**
 * @file AdminTests.cpp
 * @brief 管理者のログインの流れの自己試験。空いているポートで本当に待ち受け、HTTP でつなぐ。
 *        機器（nginx が渡す指紋の頭）・パスワード・TOTP・止める・Cookie・トークン・ログインの記録・ページのファイル。
 */
namespace AdminTest
{
    using Test::Result;
    using Test::Check;
    using json = nlohmann::json;

    const std::string FP1(40, 'a');   ///< 登録する機器1の指紋
    const std::string FP2(40, 'b');   ///< 登録する機器2の指紋
    const std::string FP_UNKNOWN(40, 'c');
    const char* PASSWORD = "正しいパスワード";

    /// @brief Set-Cookie の頭から、ログインの Cookie の値を取り出す
    std::string CookieValue(const httplib::Result& res)
    {
        if (!res) return std::string();
        const std::string sc = res->get_header_value("Set-Cookie");
        const std::string key = std::string(AdminAuth::COOKIE_NAME) + "=";
        if (sc.rfind(key, 0) != 0) return std::string();
        return sc.substr(key.size(), sc.find(';') - key.size());
    }

    void TestLoginFlow(Result& r)
    {
        const std::string path = TestDb::NewPath("admin");
        const auto webDir = std::filesystem::temp_directory_path() / ("rank_test_web_" + std::to_string(NowMs()));
        std::filesystem::create_directories(webDir);
        { std::ofstream f(webDir / "index.html"); f << "<p>admin page</p>"; }
        {
            DbWorker w;
            w.Start(path);
            const Crypto::Bytes secret = Crypto::RandomBytes(Crypto::TOTP_SECRET_BYTES);
            w.Run([&](Db& db) {
                Schema::Migrate(db);
                std::string hash;
                Crypto::PasswordHash(PASSWORD, hash, true);   // 試験だけ一番軽い強さ
                AdminAuth::CreateAdmin(db, "admin", hash, secret, NowMs());
                AdminAuth::AddDevice(db, "pc1", FP1, NowMs());
                AdminAuth::AddDevice(db, "pc2", FP2, NowMs());
                }).get();
                DbReader reader(path);

                HttpApi::Context ctx;
                ctx.reader = &reader;
                ctx.worker = &w;
                ctx.startedMs = NowMs();
                ctx.version = "test";
                ctx.webDir = webDir.string();

                httplib::Server svr;
                HttpApi::Configure(svr, 2);
                HttpApi::Register(svr, ctx);
                const int port = svr.bind_to_any_port("127.0.0.1");
                std::thread th([&] { svr.listen_after_bind(); });
                svr.wait_until_ready();

                httplib::Client cli("127.0.0.1", port);
                cli.set_connection_timeout(2, 0);
                cli.set_read_timeout(5, 0);
                const std::string api = HttpApi::PREFIX;
                auto codeAt = [&](int64_t offset) {
                    char b[8];
                    std::snprintf(b, sizeof(b), "%06u", Crypto::TotpCode(secret, Crypto::TotpStep(NowMs()) + offset));
                    return std::string(b);
                    };
                auto login = [&](const std::string& password, const std::string& code, const std::string& fp, const std::string& ip) {
                    httplib::Headers h{ { HttpApi::FINGERPRINT_HEADER, fp } };
                    if (!ip.empty()) h.emplace("X-Real-IP", ip);
                    const json body = { { "name", "admin" }, { "password", password }, { "code", code } };
                    return cli.Post(api + "/login", h, body.dump(), "application/json");
                    };
                auto me = [&](const std::string& cookie, const std::string& fp) {
                    httplib::Headers h{ { HttpApi::FINGERPRINT_HEADER, fp } };
                    if (!cookie.empty()) h.emplace("Cookie", std::string(AdminAuth::COOKIE_NAME) + "=" + cookie);
                    return cli.Get(api + "/me", h);
                    };

                // --- 1枚目：機器 ---
                auto noDev = cli.Get(api + "/me");
                Check(r, noDev && noDev->status == 403, "admin: 機器の指紋が無い要求は 403（ログイン画面にも届かない）");
                auto unknownDev = login(PASSWORD, codeAt(0), FP_UNKNOWN, "");
                Check(r, unknownDev && unknownDev->status == 403, "admin: 登録していない機器からはログインできない");
                auto noCookie = me("", FP1);
                Check(r, noCookie && noCookie->status == 401, "admin: 登録した機器でも、ログインしていなければ 401");
                auto page = cli.Get("/admin/", httplib::Headers{ { HttpApi::FINGERPRINT_HEADER, FP1 } });
                Check(r, page && page->status == 200 && page->body.find("admin page") != std::string::npos &&
                    page->get_header_value("Content-Security-Policy").find("default-src 'self'") != std::string::npos,
                    "admin: 管理ページのファイルが出て、CSP の頭が付く");
                auto pageNoDev = cli.Get("/admin/");
                Check(r, pageNoDev && pageNoDev->status == 403, "admin: 管理ページのファイルも、機器が無ければ出さない");

                // --- 2・3枚目：パスワードと TOTP ---
                auto notJson = cli.Post(api + "/login", httplib::Headers{ { HttpApi::FINGERPRINT_HEADER, FP1 } }, "name=admin", "text/plain");
                Check(r, notJson && notJson->status == 415, "admin: JSON でないログインは断る（ほかのサイトのフォームから送らせない）");
                auto badPw = login("違うパスワード", codeAt(0), FP1, "");
                Check(r, badPw && badPw->status == 401 && badPw->body.find("login_failed") != std::string::npos,
                    "admin: パスワードが違えば 401（どれが違ったかは返さない）");

                const std::string code0 = codeAt(0);
                auto ok = login(PASSWORD, code0, FP1, "");
                const std::string cookie = CookieValue(ok);
                const std::string sc = ok ? ok->get_header_value("Set-Cookie") : "";
                Check(r, ok && ok->status == 200 && cookie.size() == 64, "admin: 合っていればログインでき、Cookie を渡す");
                Check(r, sc.find("HttpOnly") != std::string::npos && sc.find("Secure") != std::string::npos &&
                    sc.find("SameSite=Strict") != std::string::npos && sc.find("Path=/admin") != std::string::npos,
                    "admin: Cookie は HttpOnly・Secure・SameSite=Strict・Path=/admin");

                auto mine = me(cookie, FP1);
                bool meOk = false;
                if (mine && mine->status == 200)
                {
                    const json j = json::parse(mine->body, nullptr, false);
                    meOk = !j.is_discarded() && j.value("name", "") == "admin" && j.value("via", "") == "cookie" &&
                        j.value("failures_since", 0) >= 1;
                }
                Check(r, meOk, "admin: ログインした Cookie で自分の情報が読め、前回からの失敗の数が出る");

                auto reuse = login(PASSWORD, code0, FP1, "");
                Check(r, reuse && reuse->status == 401, "admin: 同じ TOTP のコードは2回使えない");
                auto otherDev = me(cookie, FP2);
                Check(r, otherDev && otherDev->status == 401, "admin: Cookie を別の機器へ持ち出しても使えない");

                httplib::Headers ch{ { HttpApi::FINGERPRINT_HEADER, FP1 }, { "Cookie", std::string(AdminAuth::COOKIE_NAME) + "=" + cookie } };
                auto logins = cli.Get(api + "/logins?limit=10", ch);
                bool logOk = false;
                if (logins && logins->status == 200)
                {
                    const std::string b = logins->body;
                    logOk = b.find("\"ok\"") != std::string::npos && b.find("bad_password") != std::string::npos &&
                        b.find("bad_code") != std::string::npos;
                }
                Check(r, logOk, "admin: ログインの記録に、成功・パスワード違い・コード違いが残る");

                // --- 止める（管理者名＋IP ごと）---
                bool allFailed = true;
                for (int i = 0; i < AdminAuth::LOCK_FAILS; ++i)
                {
                    auto f = login("違うパスワード", "000000", FP1, "10.0.0.9");
                    if (!f || f->status != 401) allFailed = false;
                }
                auto locked = login(PASSWORD, codeAt(1), FP1, "10.0.0.9");
                Check(r, allFailed && locked && locked->status == 429, "admin: 5回続けて失敗した IP からは、合っていても 429 で止める");
                auto otherIp = login(PASSWORD, codeAt(1), FP1, "");
                const std::string cookie2 = CookieValue(otherIp);
                Check(r, otherIp && otherIp->status == 200, "admin: 止めるのはその IP だけ（ほかの場所からの本人は入れる）");

                // --- ログアウト ---
                httplib::Headers ch2{ { HttpApi::FINGERPRINT_HEADER, FP1 }, { "Cookie", std::string(AdminAuth::COOKIE_NAME) + "=" + cookie2 } };
                auto out = cli.Post(api + "/logout", ch2, "{}", "application/json");
                Check(r, out && out->status == 200 && out->get_header_value("Set-Cookie").find("Max-Age=0") != std::string::npos,
                    "admin: ログアウトでブラウザの Cookie も消させる");
                auto afterOut = me(cookie2, FP1);
                Check(r, afterOut && afterOut->status == 401, "admin: ログアウトした Cookie はサーバー側でも使えない");

                // --- 専用の道具のトークン ---
                const std::string token = Crypto::ToHex(Crypto::RandomBytes(32));
                const std::string oldToken = Crypto::ToHex(Crypto::RandomBytes(32));
                w.Run([&](Db& db) {
                    AdminAuth::CreateToken(db, "tool", "admin", Crypto::Sha256(token), NowMs(), NowMs() + 86400000LL);
                    AdminAuth::CreateToken(db, "old", "admin", Crypto::Sha256(oldToken), NowMs() - 2000, NowMs() - 1000);
                    }).get();
                    auto viaToken = cli.Get(api + "/me", httplib::Headers{ { HttpApi::FINGERPRINT_HEADER, FP1 }, { "Authorization", "Bearer " + token } });
                    Check(r, viaToken && viaToken->status == 200 && viaToken->body.find("\"token\"") != std::string::npos,
                        "admin: 専用の道具は、トークンで同じ API を読める");
                    auto expired = cli.Get(api + "/me", httplib::Headers{ { HttpApi::FINGERPRINT_HEADER, FP1 }, { "Authorization", "Bearer " + oldToken } });
                    Check(r, expired && expired->status == 401, "admin: 期限の切れたトークンは使えない");
                    w.Run([](Db& db) { AdminAuth::RevokeToken(db, "tool", NowMs()); }).get();
                    auto revoked = cli.Get(api + "/me", httplib::Headers{ { HttpApi::FINGERPRINT_HEADER, FP1 }, { "Authorization", "Bearer " + token } });
                    Check(r, revoked && revoked->status == 401, "admin: 取り消したトークンは使えない");

                    // --- 機器の取り消し ---
                    w.Run([](Db& db) { AdminAuth::RevokeDevice(db, "pc1", NowMs()); }).get();
                    auto revokedDev = me(cookie, FP1);
                    Check(r, revokedDev && revokedDev->status == 403, "admin: 取り消した機器は、ログイン中の Cookie があっても入れない");

                    const int64_t lockedRows = w.Run([](Db& db) {
                        Stmt s = db.Prepare("SELECT count(*) FROM admin_logins WHERE result = 'locked' AND ip = '10.0.0.9'");
                        s.Step();
                        return s.Int64(0);
                        }).get();
                        Check(r, lockedRows == 1, "admin: 止めた要求も、IP つきで記録に残る");

                        svr.stop();
                        th.join();
                        reader.CloseThisThread();
        }
        TestDb::Remove(path);
        std::error_code ec;
        std::filesystem::remove_all(webDir, ec);
    }

    /// @brief 手元の開発（--dev-no-cert）：機器の確かめを外しても、ログインは要る
    void TestDevNoCert(Result& r)
    {
        const std::string path = TestDb::NewPath("devnocert");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            DbReader reader(path);
            HttpApi::Context ctx;
            ctx.reader = &reader;
            ctx.worker = &w;
            ctx.devNoCert = true;
            httplib::Server svr;
            HttpApi::Configure(svr, 2);
            HttpApi::Register(svr, ctx);
            const int port = svr.bind_to_any_port("127.0.0.1");
            std::thread th([&] { svr.listen_after_bind(); });
            svr.wait_until_ready();
            httplib::Client cli("127.0.0.1", port);
            auto res = cli.Get(std::string(HttpApi::PREFIX) + "/me");
            Check(r, res && res->status == 401, "admin: --dev-no-cert でも、ログインしていなければ 401（機器の 403 は出さない）");
            svr.stop();
            th.join();
            reader.CloseThisThread();
        }
        TestDb::Remove(path);
    }
}

void RunAdminTests(Test::Result& r)
{
    AdminTest::TestLoginFlow(r);
    AdminTest::TestDevNoCert(r);
}