#include "Crypto.h"
#include "HttpApi.h"
#include "MatchDb.h"
#include "PlayerApi.h"
#include "PlayerAuth.h"
#include "ReplayDb.h"
#include "Schema.h"
#include "TestDb.h"
#include "httplib.h"
#include "nlohmann/json.hpp"
#include "../GameServerTests/TestCheck.h"
#include "Net/ReplayFile.h"
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

/**
 * @file PlayerTests.cpp
 * @brief プレイヤーのアカウント（B2a）の自己試験。形の決まり・復旧コード・段位の区切りと、
 *        空いているポートで本当に待ち受けての登録・ログイン・止める・表示名・ログアウト・復旧・削除・同時の登録。
 */
namespace PlayerTest
{
    using Test::Result;
    using Test::Check;
    using json = nlohmann::json;

    void TestRules(Result& r)
    {
        using PlayerAuth::ValidName;
        using PlayerAuth::ValidPassword;
        Check(r, ValidName("abc") && ValidName("A_1") && ValidName(std::string(16, 'x')) && !ValidName("ab") &&
            !ValidName(std::string(17, 'x')) && !ValidName("a b") && !ValidName("ab-c") && !ValidName("日本語の名"),
            "player: ID と表示名は英数字と _ の 3〜16文字");
        Check(r, ValidPassword("12345678") && ValidPassword(std::string(64, '!')) && !ValidPassword("1234567") &&
            !ValidPassword(std::string(65, 'a')) && !ValidPassword("pass word") && !ValidPassword("パスワードです"),
            "player: パスワードは空白を除く英数字と記号の 8〜64文字");

        const std::string code = PlayerAuth::NewRecoveryCode();
        Check(r, code.size() == 19 && code[4] == '-' && code[9] == '-' && code[14] == '-' &&
            PlayerAuth::NormalizeRecoveryCode(code).size() == 16 && code != PlayerAuth::NewRecoveryCode(),
            "player: 復旧コードは 4字ずつ - で区切った16字（毎回違う）");
        std::string lower = code;
        for (char& ch : lower) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        Check(r, PlayerAuth::NormalizeRecoveryCode(" " + lower + " ") == PlayerAuth::NormalizeRecoveryCode(code),
            "player: 復旧コードは小文字・空白まじりでも同じに読む");
        Check(r, PlayerAuth::NormalizeRecoveryCode("ABCD-EFGH-JKLM-NPQ0").empty() && PlayerAuth::NormalizeRecoveryCode("ABCD").empty(),
            "player: 使わない字（0 など）や長さの違う復旧コードは読まない");

        using PlayerAuth::TierOf;
        Check(r, TierOf(3.99).index == 0 && TierOf(4.0).index == 1 && TierOf(7.99).index == 2 && TierOf(8.0).index == 3 &&
            std::string(TierOf(8.0).name) == "silver" && TierOf(8.0).division == 1,
            "player: 段位の区切りは下を含み上を含まない（4 ちょうどはブロンズ2、8 ちょうどはシルバー1）");
        Check(r, TierOf(35.99).index == 16 && TierOf(36.0).index == 17 && TierOf(100.0).index == 17 &&
            std::string(TierOf(36.0).name) == "master" && TierOf(36.0).division == 3 &&
            TierOf(-5.0).index == 0 && TierOf(std::nan("")).index == 0,
            "player: 36 からはマスター3、マイナスや NaN はブロンズ1");
    }

    void TestFlow(Result& r)
    {
        const std::string path = TestDb::NewPath("player");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            DbReader reader(path);

            HttpApi::Context ctx;
            ctx.reader = &reader;
            ctx.worker = &w;
            ctx.startedMs = NowMs();
            ctx.version = "test";
            httplib::Server svr;
            HttpApi::Configure(svr, 4);
            HttpApi::Register(svr, ctx);
            PlayerApi::Register(svr, ctx);
            const int port = svr.bind_to_any_port("127.0.0.1");
            std::thread th([&] { svr.listen_after_bind(); });
            svr.wait_until_ready();

            httplib::Client cli("127.0.0.1", port);
            cli.set_connection_timeout(2, 0);
            cli.set_read_timeout(10, 0);
            auto post = [&](const std::string& p, const json& body, const std::string& token = "", const std::string& ip = "") {
                httplib::Headers h;
                if (!token.empty()) h.emplace("Authorization", "Bearer " + token);
                if (!ip.empty()) h.emplace("X-Real-IP", ip);
                return cli.Post(std::string(PlayerApi::PREFIX) + p, h, body.dump(), "application/json");
                };
            auto me = [&](const std::string& token) {
                httplib::Headers h;
                if (!token.empty()) h.emplace("Authorization", "Bearer " + token);
                return cli.Get(std::string(PlayerApi::PREFIX) + "/me", h);
                };
            auto body = [](const httplib::Result& res) { return res ? json::parse(res->body, nullptr, false) : json(); };
            auto status = [](const httplib::Result& res) { return res ? res->status : -1; };
            auto error = [&](const httplib::Result& res) {
                const json j = body(res);
                return j.is_object() && j.contains("error") && j["error"].is_string() ? j["error"].get<std::string>() : std::string();
                };
            auto login = [&](const std::string& id, const std::string& pw, bool remember = false, const std::string& ip = "") {
                return post("/login", { { "login_id", id }, { "password", pw }, { "remember", remember } }, "", ip);
                };

            // --- 登録 ---
            auto reg = post("/register", { { "login_id", "Alice_01" }, { "password", "pass-word-1" }, { "display_name", "AliceA" } });
            const std::string code1 = body(reg).value("recovery_code", "");
            Check(r, status(reg) == 201 && code1.size() == 19, "player: 登録すると 201 と復旧コード（1回だけ）");
            Check(r, error(post("/register", { { "login_id", "alice_01" }, { "password", "pass-word-1" }, { "display_name", "Other1" } })) == "login_id_taken",
                "player: ログイン ID は大文字と小文字だけの違いでも重ならない（409）");
            Check(r, error(post("/register", { { "login_id", "Other_1" }, { "password", "pass-word-1" }, { "display_name", "alicea" } })) == "display_name_taken",
                "player: 表示名も大文字と小文字だけの違いでも重ならない（409）");
            Check(r, error(post("/register", { { "login_id", "a" }, { "password", "pass-word-1" }, { "display_name", "Other1" } })) == "invalid_login_id" &&
                error(post("/register", { { "login_id", "Other_1" }, { "password", "short" }, { "display_name", "Other1" } })) == "invalid_password" &&
                error(post("/register", { { "login_id", "Other_1" }, { "password", "pass-word-1" }, { "display_name", "名前" } })) == "invalid_display_name",
                "player: 形の違う ID・パスワード・表示名は 400 で、どれが違うかを返す");
            auto notJson = cli.Post("/api/register", "login_id=x", "text/plain");
            Check(r, status(notJson) == 415, "player: JSON でない本文は 415");

            // --- ログイン ---
            Check(r, error(login("Alice_01", "wrong-password")) == "login_failed" && error(login("Nobody_9", "pass-word-1")) == "login_failed",
                "player: パスワード違いも、無い ID も同じ login_failed（どちらが違ったかは返さない）");
            const int64_t t0 = NowMs();
            auto l1 = login("ALICE_01", "pass-word-1", false);
            const std::string tok1 = body(l1).value("token", "");
            const int64_t exp1 = body(l1).value("expires_at", (int64_t)0);
            Check(r, status(l1) == 200 && tok1.size() == 64 && body(l1).value("display_name", "") == "AliceA" &&
                std::llabs(exp1 - (t0 + PlayerAuth::SESSION_MS)) < 60000,
                "player: ID の大文字小文字を変えてもログインでき、保存しないトークンは12時間");
            auto l2 = login("Alice_01", "pass-word-1", true);
            const std::string tok2 = body(l2).value("token", "");
            Check(r, status(l2) == 200 && tok2 != tok1 &&
                std::llabs(body(l2).value("expires_at", (int64_t)0) - (t0 + PlayerAuth::REMEMBER_MS)) < 60000,
                "player: 保存するトークンは7日");
            Check(r, status(me(tok1)) == 401 && error(me(tok1)) == "logged_in_elsewhere",
                "player: ログインは1か所だけ。後からログインすると、前のトークンは 401 logged_in_elsewhere（B2c）");

            auto m1 = me(tok2);
            const json mj = body(m1);
            Check(r, status(m1) == 200 && mj.value("display_name", "") == "AliceA" && mj.value("season", "") == "Season 1" &&
                mj["modes"].is_array() && mj["modes"].size() == 3 && mj["modes"][0].value("mode", "") == "1v1" &&
                mj["modes"][0].value("placements_left", 0) == 5 && mj["modes"][0]["tier"].is_null(),
                "player: /api/me は表示名・シーズン・3モード（判定中は段位を出さない）");
            Check(r, status(me("")) == 401 && error(me(std::string(64, 'a'))) == "unauthorized" && status(me(tok2)) == 200,
                "player: トークンが無い・知らないなら 401 unauthorized（別の場所の印は付けない）");

            // --- 止める（アカウント＋IP） ---
            for (int i = 0; i < PlayerAuth::LOCK_FAILS; ++i) login("Alice_01", "wrong-password", false, "10.0.0.1");
            auto locked = login("Alice_01", "pass-word-1", false, "10.0.0.1");
            Check(r, status(locked) == 429 && error(locked) == "locked" && body(locked).value("retry_after_ms", (int64_t)0) > 0,
                "player: 同じ IP から5回失敗したら、正しいパスワードでも止める（429）");
            auto l3 = login("Alice_01", "pass-word-1", false, "10.0.0.2");
            const std::string tok3 = body(l3).value("token", "");
            Check(r, status(l3) == 200, "player: 別の IP からの本人は止めない（他人が本人を締め出せない）");

            // --- 表示名 ---
            auto rn = post("/me/display-name", { { "display_name", "AliceB" } }, tok3);
            Check(r, status(rn) == 200 && body(me(tok3)).value("display_name", "") == "AliceB", "player: 表示名を変えられる");
            auto rn2 = post("/me/display-name", { { "display_name", "AliceC" } }, tok3);
            Check(r, error(rn2) == "too_soon" && body(rn2).value("retry_after_ms", (int64_t)0) > 0, "player: 表示名は1日に1回まで（429）");
            auto regB = post("/register", { { "login_id", "Bob_02" }, { "password", "bob-pass-2" }, { "display_name", "BobB" } });
            const std::string tokB = body(login("Bob_02", "bob-pass-2")).value("token", "");
            Check(r, status(regB) == 201 && error(post("/me/display-name", { { "display_name", "aliceb" } }, tokB)) == "display_name_taken",
                "player: ほかの人の表示名には変えられない（大文字と小文字は区別しない）");
            Check(r, status(post("/me/display-name", { { "display_name", "BobC" } })) == 401, "player: トークンが無ければ表示名は変えられない");

            // --- ログアウト ---
            Check(r, status(post("/logout", json::object(), tok3)) == 200 && error(me(tok3)) == "unauthorized" &&
                error(me(tok2)) == "logged_in_elsewhere",
                "player: ログアウトしたトークンは unauthorized、置き換えられたトークンは logged_in_elsewhere のまま");

            // --- 復旧 ---
            Check(r, error(post("/recover", { { "login_id", "Alice_01" }, { "recovery_code", PlayerAuth::NewRecoveryCode() },
                { "new_password", "new-pass-1" } }, "", "10.0.0.3")) == "login_failed",
                "player: 違う復旧コードでは変えられない");
            std::string lowerCode = code1;
            for (char& ch : lowerCode) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
            auto rec = post("/recover", { { "login_id", "alice_01" }, { "recovery_code", lowerCode }, { "new_password", "new-pass-1" } });
            const std::string code2 = body(rec).value("recovery_code", "");
            Check(r, status(rec) == 200 && code2.size() == 19 && code2 != code1, "player: 復旧コードでパスワードを変え、新しい復旧コードが出る");
            Check(r, status(me(tok2)) == 401 && error(login("Alice_01", "pass-word-1")) == "login_failed" &&
                status(login("Alice_01", "new-pass-1")) == 200,
                "player: 復旧すると前のトークンと前のパスワードは使えず、新しいパスワードで入れる");
            Check(r, error(post("/recover", { { "login_id", "Alice_01" }, { "recovery_code", code1 }, { "new_password", "new-pass-2" } })) == "login_failed",
                "player: 使った復旧コードはもう使えない");

            // --- 削除 ---
            const std::string tokA = body(login("Alice_01", "new-pass-1")).value("token", "");
            Check(r, error(post("/me/delete", { { "password", "wrong-password" } }, tokA, "10.0.0.4")) == "login_failed",
                "player: 削除はパスワードが違えばしない");
            Check(r, status(post("/me/delete", { { "password", "new-pass-1" } }, tokA)) == 200 && status(me(tokA)) == 401 &&
                error(login("Alice_01", "new-pass-1")) == "login_failed",
                "player: 削除するとトークンもログインも使えない");
            Check(r, status(post("/me/delete", { { "password", "bob-pass-2" } }, tokB)) == 200,
                "player: 2人目を削除しても失敗しない（ID・表示名は NULL で重ならない）");
            const int64_t nulls = w.Run([](Db& db) {
                Stmt st = db.Prepare("SELECT count(*) FROM accounts WHERE login_id IS NULL AND display_name IS NULL AND password_hash IS NULL "
                    "AND recovery_hash IS NULL AND deleted_at IS NOT NULL");
                st.Step();
                return st.Int64(0);
                }).get();
                Check(r, nulls == 2, "player: 削除しても行は残り、ID・表示名・ハッシュは NULL になる");
                Check(r, status(post("/register", { { "login_id", "Alice_01" }, { "password", "pass-word-1" }, { "display_name", "AliceA" } })) == 201,
                    "player: 削除した人の ID と表示名で、また登録できる");

                // --- 同時の登録：同じ ID で4本同時に送っても、通るのは1つだけ ---
                std::atomic<int> created{ 0 }, taken{ 0 };
                std::vector<std::thread> ths;
                for (int i = 0; i < 4; ++i)
                    ths.emplace_back([&, i] {
                    httplib::Client c2("127.0.0.1", port);
                    c2.set_read_timeout(10, 0);
                    const json b = { { "login_id", "Same_Id" }, { "password", "pass-word-1" }, { "display_name", "Same" + std::to_string(i) } };
                    auto res = c2.Post("/api/register", b.dump(), "application/json");
                    if (res && res->status == 201) ++created;
                    else if (res && res->status == 409) ++taken;
                        });
                for (auto& t : ths) t.join();
                Check(r, created == 1 && taken == 3, "player: 同じ ID を同時に4つ登録しても、通るのは1つだけ");

                svr.stop();
                th.join();
                reader.CloseThisThread();
        }
        TestDb::Remove(path);
    }

    /// @brief 時刻を進めて：保存するログインが延びる・止めが5分で解ける・保存しないログインは12時間で切れる
    /// @brief 戦績とリプレイの API（R2b）：自分のいた試合だけ見える・全員の表・ページ送り・リプレイを確かめてから返す
    void TestRecords(Result& r)
    {
        const std::string path = TestDb::NewPath("player_records");
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("fa_replay_api_" + std::to_string(NowMs()));
        std::filesystem::create_directories(dir);
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            DbReader reader(path);
            const int64_t t0 = 1'800'000'000'000;
            PlayerAuth::Register(w, reader, "Rec_A", "rec-pass-a", "RecA", t0);
            PlayerAuth::Register(w, reader, "Rec_B", "rec-pass-b", "RecB", t0);
            const std::string tokA = PlayerAuth::Login(w, reader, "Rec_A", "rec-pass-a", false, "1.1.1.1", NowMs()).token;
            const std::string tokB = PlayerAuth::Login(w, reader, "Rec_B", "rec-pass-b", false, "1.1.1.2", NowMs()).token;

            // 1対1の要約（席0 がチーム0、席1 がチーム1）
            auto summary = [t0](uint64_t sid, uint8_t winner) {
                AdminMatchSummary s{};
                s.sessionId = sid;
                s.startedMs = t0 - 120000;
                s.endedMs = t0;
                s.mode = 0;
                s.seats = 2;
                s.endReason = END_SCORE;
                s.winnerTeam = winner;
                s.rounds = 6;
                s.teamRounds[0] = 5;
                s.teamRounds[1] = 1;
                std::memcpy(s.map, "Ledge", 5);
                s.seat[0].team = 0;
                s.seat[0].kills = 5;
                s.seat[0].deaths = 1;
                s.seat[1].team = 1;
                s.seat[1].kills = 1;
                s.seat[1].deaths = 5;
                s.result[0].damage = 520;
                s.result[0].firstKills = 3;
                s.result[0].hits = 40;
                s.result[0].fired = 90;
                s.result[0].roundsIn = 6;
                s.result[0].goneRound = GONE_NEVER;
                s.result[1].damage = 130;
                s.result[1].roundsIn = 6;
                s.result[1].goneRound = GONE_NEVER;
                return s;
                };
            // リプレイのファイル：頭・試合の情報（検知のモードは外す）・検知1件・終わり。
            // プレイヤーには検知の記録を抜き、検知のモードを伏せた版（sent）が届く（R3c）
            auto record = [](std::string& out, Replay::Rec kind, const void* body, size_t len) {
                out += (char)kind;
                out += (char)(len & 0xFF);
                out += (char)(len >> 8);
                out.append((const char*)body, len);
                };
            Replay::FileHead fileHead{};
            std::memcpy(fileHead.magic, Replay::MAGIC, sizeof(fileHead.magic));
            fileHead.version = Replay::FORMAT_VERSION;
            fileHead.protocol = PROTOCOL_VERSION;
            Replay::Info replayInfo{};
            replayInfo.sessionId = 101;
            replayInfo.port = 7800;
            replayInfo.seats = 2;
            replayInfo.detectMode = 2;
            Replay::DetectRec detected{};
            detected.seat = 1;
            detected.kind = 5;
            detected.count = 3;
            const Replay::EndRec replayEnd{};
            std::string data((const char*)&fileHead, sizeof(fileHead)), sent = data;
            record(data, Replay::Rec::Info, &replayInfo, sizeof(replayInfo));
            record(data, Replay::Rec::Detect, &detected, sizeof(detected));
            record(data, Replay::Rec::End, &replayEnd, sizeof(replayEnd));
            replayInfo.detectMode = Replay::DETECT_MODE_HIDDEN;
            record(sent, Replay::Rec::Info, &replayInfo, sizeof(replayInfo));
            record(sent, Replay::Rec::End, &replayEnd, sizeof(replayEnd));
            const Crypto::Bytes sha = Crypto::Sha256(data);
            int64_t idWin = 0, idLose = 0, idB = 0;
            std::string file;
            w.Run([&](Db& db) {
                Transaction tx(db);
                const int64_t accA = [&] { Stmt st = db.Prepare("SELECT id FROM accounts WHERE login_id = 'Rec_A'"); st.Step(); return st.Int64(0); }();
                const int64_t accB = [&] { Stmt st = db.Prepare("SELECT id FROM accounts WHERE login_id = 'Rec_B'"); st.Step(); return st.Int64(0); }();
                // 試合 101：A（席0）が勝ち、席1 はゲスト。リプレイあり。試合 102：A が負け。試合 103：B だけ
                const uint64_t sids[3] = { 101, 102, 103 };
                const uint8_t winners[3] = { 0, 1, 0 };
                for (int k = 0; k < 3; ++k)
                {
                    const MatchDb::MatchRow row = MatchDb::FromSummary(7800, summary(sids[k], winners[k]), true);
                    MatchDb::Insert(db, row);
                    db.Prepare("INSERT INTO lineups (session_id, port, mode, created_at, status, created_hash) VALUES (?, 7800, 0, ?, 1, ?)")
                        .Bind(1, (int64_t)sids[k]).Bind(2, t0).BindBlob(3, sha.data(), sha.size()).Run();
                    db.Prepare("INSERT INTO lineup_seats (session_id, port, seat, account_id, team, is_test) VALUES (?, 7800, 0, ?, 0, 0)")
                        .Bind(1, (int64_t)sids[k]).Bind(2, k == 2 ? accB : accA).Run();
                    db.Prepare("INSERT INTO lineup_seats (session_id, port, seat, account_id, team, is_test) VALUES (?, 7800, 1, NULL, 1, 0)")
                        .Bind(1, (int64_t)sids[k]).Run();
                    if (k == 0)
                    {
                        const ReplayDb::ReplayRow rp = ReplayDb::FromSummary(row, (uint32_t)data.size(), sha.data());
                        ReplayDb::Insert(db, rp, sids[k], 7800);
                        file = rp.file;
                    }
                }
                Stmt ids = db.Prepare("SELECT session_id, id FROM matches ORDER BY session_id");
                while (ids.Step()) (ids.Int64(0) == 101 ? idWin : ids.Int64(0) == 102 ? idLose : idB) = ids.Int64(1);
                tx.Commit();
                }).get();
                {
                    std::ofstream out(dir / file, std::ios::binary);
                    out << data;
                }

                HttpApi::Context ctx;
                ctx.reader = &reader;
                ctx.worker = &w;
                ctx.startedMs = NowMs();
                ctx.version = "test";
                ctx.replayDir = dir.string();
                httplib::Server svr;
                HttpApi::Configure(svr, 4);
                HttpApi::Register(svr, ctx);
                PlayerApi::Register(svr, ctx);
                const int port = svr.bind_to_any_port("127.0.0.1");
                std::thread th([&] { svr.listen_after_bind(); });
                svr.wait_until_ready();
                httplib::Client cli("127.0.0.1", port);
                cli.set_connection_timeout(2, 0);
                cli.set_read_timeout(10, 0);
                auto get = [&](const std::string& p, const std::string& token) {
                    httplib::Headers h;
                    if (!token.empty()) h.emplace("Authorization", "Bearer " + token);
                    return cli.Get(std::string(PlayerApi::PREFIX) + p, h);
                    };
                auto body = [](const httplib::Result& res) { return res ? json::parse(res->body, nullptr, false) : json(); };
                auto status = [](const httplib::Result& res) { return res ? res->status : -1; };
                auto error = [&](const httplib::Result& res) {
                    const json j = body(res);
                    return j.is_object() && j.contains("error") && j["error"].is_string() ? j["error"].get<std::string>() : std::string();
                    };

                // 一覧：自分のいた試合だけ、新しい順
                const json listA = body(get("/matches", tokA));
                Check(r, listA.is_object() && listA["matches"].size() == 2 && listA["matches"][0]["id"] == idLose && listA["matches"][1]["id"] == idWin,
                    "records: 自分のいた試合だけが新しい順に出る");
                if (listA.is_object() && listA["matches"].size() == 2)
                {
                    const json& win = listA["matches"][1];
                    Check(r, win["result"] == "win" && win["replay"] == true && win["mode"] == "1v1" && win["map"] == "Ledge" &&
                        win["me"]["damage"] == 520 && win["me"]["first_kills"] == 3 && win["me"]["outcome"] == "played" &&
                        win["team_rounds"][0] == 5 && win["team_rounds"][1] == 1,
                        "records: 結果・自分の成績・リプレイがあるかが分かる");
                    Check(r, listA["matches"][0]["result"] == "lose" && listA["matches"][0]["replay"] == false, "records: 負けとリプレイの無い試合");
                }
                const json page = body(get("/matches?limit=1", tokA));
                const json next = body(get("/matches?before=" + std::to_string(idLose), tokA));
                Check(r, page["matches"].size() == 1 && page["matches"][0]["id"] == idLose && next["matches"].size() == 1 && next["matches"][0]["id"] == idWin,
                    "records: limit と before でページを送れる");
                const json listB = body(get("/matches", tokB));
                Check(r, listB["matches"].size() == 1 && listB["matches"][0]["id"] == idB, "records: ほかの人の一覧には、自分の試合だけ");
                Check(r, status(get("/matches", "")) == 401 && error(get("/matches?limit=abc", tokA)) == "bad_request",
                    "records: ログインが要る・数でない数は 400");

                // 試合の表：その試合にいた人だけ
                const json detail = body(get("/matches/" + std::to_string(idWin), tokA));
                Check(r, detail.is_object() && detail["result"] == "win" && detail["end"] == "score" && detail["replay"]["available"] == true &&
                    detail["replay"]["bytes"] == (int64_t)data.size() && detail["players"].size() == 2,
                    "records: 試合の表に結果とリプレイの大きさが出る");
                if (detail.is_object() && detail["players"].size() == 2)
                {
                    const json& p0 = detail["players"][0];
                    const json& p1 = detail["players"][1];
                    Check(r, p0["me"] == true && p0["name"] == "RecA" && p0["guest"] == false && p0["kills"] == 5 && p0["damage"] == 520,
                        "records: 自分の行には表示名と成績");
                    Check(r, p1["me"] == false && p1["guest"] == true && p1["name"].is_null() && !p1.contains("account_id"),
                        "records: ゲストの行は名前なし・アカウントの番号は出さない");
                }
                Check(r, error(get("/matches/" + std::to_string(idWin), tokB)) == "not_found", "records: いなかった試合の表は 404");
                Check(r, error(get("/matches/x1", tokA)) == "bad_request", "records: 番号でない番号は 400");

                // リプレイ：中身と指紋を確かめてから、検知の記録を抜いて返す（R3c）
                const auto rep = get("/replays/" + std::to_string(idWin), tokA);
                Check(r, status(rep) == 200 && rep->body == sent && rep->get_header_value("X-Replay-Sha256") == Crypto::ToHex(Crypto::Sha256(sent)),
                    "records: リプレイを落とせて、検知の記録は抜いてあり、渡した中身の指紋が付く");
                Check(r, error(get("/replays/" + std::to_string(idWin), tokB)) == "not_found", "records: いなかった試合のリプレイは 404");
                Check(r, error(get("/replays/" + std::to_string(idLose), tokA)) == "replay_gone", "records: リプレイの無い試合は replay_gone");
                {
                    std::ofstream out(dir / file, std::ios::binary | std::ios::app);
                    out << "x";
                }
                Check(r, error(get("/replays/" + std::to_string(idWin), tokA)) == "replay_corrupt", "records: 中身が DB と合わなければ返さない");
                w.Run([&](Db& db) { db.Prepare("UPDATE replays SET deleted_at = 1, deleted_why = 1").Run(); }).get();
                Check(r, error(get("/replays/" + std::to_string(idWin), tokA)) == "replay_gone", "records: 消したリプレイは replay_gone");

                svr.stop();
                th.join();
                reader.CloseThisThread();
        }
        TestDb::Remove(path);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    void TestTimes(Result& r)
    {
        const std::string path = TestDb::NewPath("player_times");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            DbReader reader(path);
            const int64_t t0 = 1'800'000'000'000;
            PlayerAuth::Register(w, reader, "Carol_3", "carol-pass", "CarolC", t0);

            const auto keep = PlayerAuth::Login(w, reader, "Carol_3", "carol-pass", true, "1.1.1.1", t0);
            const int64_t later = t0 + 2 * 60 * 60 * 1000;   // 2時間後
            Check(r, PlayerAuth::Authenticate(w, reader, keep.token, later).has_value(), "player: 2時間後も保存するログインは使える");
            w.Run([](Db&) {}).get();   // 延ばす書き込み（待たずに渡した）が終わるのを待つ
            const int64_t exp = w.Run([&](Db& db) {
                Stmt st = db.Prepare("SELECT expires_at FROM account_sessions WHERE token_hash = ?");
                const auto h = Crypto::Sha256(keep.token);
                st.BindBlob(1, h.data(), h.size());
                st.Step();
                return st.Int64(0);
                }).get();
                Check(r, exp == later + PlayerAuth::REMEMBER_MS, "player: 保存するログインは、使うと期限が7日先へ延びる");
                // 後からログインする（保存しない）。前のログインは置き換えられる（B2c）
                const auto shortLogin = PlayerAuth::Login(w, reader, "Carol_3", "carol-pass", false, "1.1.1.1", later);
                bool replaced = false;
                Check(r, !PlayerAuth::Authenticate(w, reader, keep.token, later + 1000, &replaced).has_value() && replaced &&
                    PlayerAuth::Authenticate(w, reader, shortLogin.token, later + 1000).has_value(),
                    "player: 後からログインすると前のログインは使えず、置き換えたと分かる。後のログインは使える（B2c）");
                Check(r, !PlayerAuth::Authenticate(w, reader, shortLogin.token, later + PlayerAuth::SESSION_MS + 1, &replaced).has_value() &&
                    !replaced, "player: 保存しないログインは12時間で切れる（置き換えではない）");

                for (int i = 0; i < PlayerAuth::LOCK_FAILS; ++i) PlayerAuth::Login(w, reader, "Carol_3", "wrong-pass", false, "2.2.2.2", t0);
                Check(r, PlayerAuth::Login(w, reader, "Carol_3", "carol-pass", false, "2.2.2.2", t0 + 1000).status == PlayerAuth::Status::Locked,
                    "player: 5回失敗した直後は止められている");
                Check(r, PlayerAuth::Login(w, reader, "Carol_3", "carol-pass", false, "2.2.2.2", t0 + PlayerAuth::LOCK_MS + 1).status ==
                    PlayerAuth::Status::Ok, "player: 止めは5分で解ける");
                const int64_t rows = w.Run([](Db& db) {
                    Stmt st = db.Prepare("SELECT count(*) FROM account_login_failures");
                    st.Step();
                    return st.Int64(0);
                    }).get();
                    Check(r, rows == 0, "player: ログインできたら失敗の記録（IP）を消す");
                    reader.CloseThisThread();
        }
        TestDb::Remove(path);
    }
}

void RunPlayerTests(Test::Result& r)
{
    PlayerAuth::UseFastHashForTests(true);   // Argon2id を一番軽い強さで（試験の速さのため）
    PlayerTest::TestRules(r);
    PlayerTest::TestFlow(r);
    PlayerTest::TestRecords(r);
    PlayerTest::TestTimes(r);
    PlayerAuth::UseFastHashForTests(false);
}