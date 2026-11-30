#include "Link/AdminLink.h"   // winsock2.h を先に読む
#include "Collector.h"
#include "HttpApi.h"
#include "LineupDb.h"
#include "PlayerApi.h"
#include "PlayerAuth.h"
#include "Schema.h"
#include "TestDb.h"
#include "Net/JoinTicket.h"
#include "httplib.h"
#include "nlohmann/json.hpp"
#include "../GameServerTests/TestCheck.h"
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

/**
 * @file LineupTests.cpp
 * @brief 組んだ試合と参加券（B2c）の自己試験。組んだ知らせの DB（同じ知らせの2回目・中身の違う知らせ・無いアカウント）、
 *        試合中の見分け（終わりの知らせ・30分の期限）、/api/join-ticket（署名・中身・試合中・鍵が無いとき）、
 *        7791 の組んだ知らせと返事（AdminLink の SendAcked が返事まで送り直す・ゲームサーバーからは受けない）。
 */
namespace LineupTest
{
    using Test::Result;
    using Test::Check;
    using json = nlohmann::json;

    double SteadyMs()
    {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    }

    template<class Step, class Cond>
    bool WaitFor(double ms, Step step, Cond cond)
    {
        const double until = SteadyMs() + ms;
        while (SteadyMs() < until)
        {
            step();
            if (cond()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return cond();
    }

    int64_t Count(DbWorker& w, const std::string& sql)
    {
        return w.Run([sql](Db& db) { Stmt st = db.Prepare(sql.c_str()); st.Step(); return st.Int64(0); }).get();
    }

    /// @brief 組んだ知らせ。accounts は席ごとのアカウント（0 はゲスト）
    AdminMatchCreated MakeCreated(uint64_t session, uint16_t port, uint8_t mode, std::initializer_list<int64_t> accounts)
    {
        AdminMatchCreated m{};
        m.sessionId = session;
        m.port = port;
        m.mode = mode;
        m.createdMs = NowMs();
        int i = 0;
        for (int64_t a : accounts)
        {
            m.seat[i].accountId = a;
            m.seat[i].team = (uint8_t)(mode == 1 ? i / 2 : i);
            ++i;
        }
        m.seats = (uint8_t)i;
        return m;
    }

    AdminMatchClosed MakeClosed(uint64_t session, uint16_t port, uint8_t how)
    {
        AdminMatchClosed c{};
        c.sessionId = session;
        c.port = port;
        c.how = how;
        c.closedMs = NowMs();
        return c;
    }

    /// @brief 登録してアカウントの番号を返す
    int64_t NewAccount(DbWorker& w, DbReader& reader, const std::string& id, const std::string& name)
    {
        PlayerAuth::Register(w, reader, id, "pass-word-1", name, NowMs());
        return w.Run([id](Db& db) {
            Stmt st = db.Prepare("SELECT id FROM accounts WHERE login_id = ?");
            st.Bind(1, id);
            return st.Step() ? st.Int64(0) : (int64_t)0;
            }).get();
    }

    void TestDbRules(Result& r)
    {
        const std::string path = TestDb::NewPath("lineup_db");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            DbReader reader(path);
            const int64_t alice = NewAccount(w, reader, "Alice_01", "AliceA");
            const int64_t bob = NewAccount(w, reader, "Bob_02", "BobB");
            const int64_t now = NowMs();

            const AdminMatchCreated m = MakeCreated(0x8000000000000011ULL, 7800, 0, { alice, 0 });
            auto rec = [&](const AdminMatchCreated& x) { return w.Run([x, now](Db& db) { return LineupDb::Record(db, x, now); }).get(); };
            auto inMatch = [&](int64_t a, int64_t t) { return w.Run([a, t](Db& db) { return LineupDb::InMatch(db, a, t); }).get(); };
            Check(r, rec(m) == LineupDb::Recorded::New, "lineup: 初めての組んだ知らせは書く");
            Check(r, Count(w, "SELECT count(*) FROM lineups WHERE season_id IS NOT NULL AND status = 0") == 1 &&
                Count(w, "SELECT count(*) FROM lineup_seats WHERE account_id IS NULL") == 1,
                "lineup: シーズンが付き、ゲストの席はアカウントが NULL");
            AdminMatchCreated later = m;
            later.createdMs += 5000;   // 送り直しで時刻が違っても同じ知らせ
            Check(r, rec(later) == LineupDb::Recorded::Same && Count(w, "SELECT count(*) FROM lineup_seats") == 2,
                "lineup: 同じ知らせの2回目は何もしない（時刻は指紋に入れない）");
            AdminMatchCreated other = m;
            other.seat[1].accountId = bob;
            Check(r, rec(other) == LineupDb::Recorded::Different &&
                Count(w, "SELECT count(*) FROM lineup_seats WHERE account_id = " + std::to_string(bob)) == 0,
                "lineup: 同じ試合で中身の違う知らせは書かない");
            Check(r, inMatch(alice, now + 1000) && !inMatch(bob, now + 1000), "lineup: 組んだ試合の席の人だけが試合中");
            Check(r, !inMatch(alice, now + LineupDb::IN_MATCH_MS + 1000), "lineup: 組んでから30分たったら試合中と見ない");

            w.Run([&](Db& db) { LineupDb::Close(db, MakeClosed(m.sessionId, m.port, 0)); }).get();
            Check(r, !inMatch(alice, now + 1000) &&
                Count(w, "SELECT count(*) FROM lineups WHERE status = 1 AND closed_at IS NOT NULL") == 1,
                "lineup: 終わりの知らせで試合中が解ける");
            w.Run([&](Db& db) { LineupDb::Close(db, MakeClosed(m.sessionId, m.port, 1)); }).get();
            Check(r, Count(w, "SELECT count(*) FROM lineups WHERE status = 1") == 1, "lineup: 閉じた試合は、もう一度閉じても変わらない");

            const AdminMatchCreated ghost = MakeCreated(22, 7801, 1, { 999999, bob, 0, 0 });
            Check(r, rec(ghost) == LineupDb::Recorded::New &&
                Count(w, "SELECT count(*) FROM lineup_seats WHERE session_id = 22 AND account_id IS NULL") == 3,
                "lineup: DB に無いアカウントの席はゲストとして書く（参照の誤りで書けずに送り直しが続かない）");
            w.Run([&](Db& db) { LineupDb::Close(db, MakeClosed(22, 7801, 1)); }).get();
            Check(r, Count(w, "SELECT count(*) FROM lineups WHERE session_id = 22 AND status = 2") == 1 && !inMatch(bob, now + 1000),
                "lineup: そろわずに消えた試合も試合中が解ける");
            reader.CloseThisThread();
        }
        TestDb::Remove(path);
    }

    void TestJoinTicket(Result& r)
    {
        const std::string path = TestDb::NewPath("lineup_ticket");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            DbReader reader(path);
            SignKeyPair key;
            SignKeyFromSeed(DEV_TICKET_SEED, key);

            HttpApi::Context ctx;
            ctx.reader = &reader;
            ctx.worker = &w;
            ctx.startedMs = NowMs();
            ctx.version = "test";
            ctx.ticketKey = &key;
            httplib::Server svr;
            HttpApi::Configure(svr, 4);
            HttpApi::Register(svr, ctx);
            PlayerApi::Register(svr, ctx);
            const int port = svr.bind_to_any_port("127.0.0.1");
            std::thread th([&] { svr.listen_after_bind(); });
            svr.wait_until_ready();
            httplib::Client cli("127.0.0.1", port);
            cli.set_read_timeout(10, 0);

            const int64_t alice = NewAccount(w, reader, "Alice_01", "AliceA");
            const std::string tok = PlayerAuth::Login(w, reader, "Alice_01", "pass-word-1", false, "1.1.1.1", NowMs()).token;
            auto ask = [&](const std::string& mode, const std::string& token) {
                httplib::Headers h;
                if (!token.empty()) h.emplace("Authorization", "Bearer " + token);
                return cli.Post("/api/join-ticket", h, json{ { "mode", mode } }.dump(), "application/json");
                };
            auto decode = [](const httplib::Result& res, JoinTicket& t) {
                if (!res || res->status != 200) return false;
                const json j = json::parse(res->body, nullptr, false);
                if (!j.is_object() || !j.contains("ticket") || !j["ticket"].is_string()) return false;
                const std::string hex = j["ticket"].get<std::string>();
                if (hex.size() != sizeof(JoinTicket) * 2) return false;
                for (size_t i = 0; i < sizeof(JoinTicket); ++i)
                    ((uint8_t*)&t)[i] = (uint8_t)std::stoi(hex.substr(i * 2, 2), nullptr, 16);
                return true;
                };
            auto error = [](const httplib::Result& res) {
                const json j = res ? json::parse(res->body, nullptr, false) : json();
                return j.is_object() && j.contains("error") ? j["error"].get<std::string>() : std::string();
                };

            const int64_t t0 = NowMs();
            JoinTicket t1, t2;
            const bool got = decode(ask("2v2", tok), t1);
            Check(r, got && VerifyJoinTicket(t1, DEV_TICKET_PUBLIC_KEY), "ticket: 参加券をもらえて、開発用の公開鍵で署名が通る");
            Check(r, got && t1.body.accountId == alice && t1.body.mode == 1 && std::string(t1.body.name, strnlen(t1.body.name, 16)) == "AliceA" &&
                t1.body.flags == 0 && std::fabs(t1.body.mu - 25.0f) < 0.001f && std::fabs(t1.body.sigma - 25.0f / 3.0f) < 0.001f &&
                std::llabs(t1.body.expiresMs - (t0 + JOIN_TICKET_LIFE_MS)) < 5000,
                "ticket: 中身はアカウント・モード・表示名・最初の強さ・30秒の期限");
            Check(r, decode(ask("2v2", tok), t2) && std::memcmp(t1.body.nonce, t2.body.nonce, sizeof(t1.body.nonce)) != 0,
                "ticket: 毎回違う乱数（ロビーが2回目を見分ける）");
            JoinTicket forged = t1;
            forged.body.accountId += 1;
            Check(r, !VerifyJoinTicket(forged, DEV_TICKET_PUBLIC_KEY), "ticket: 中身を書き換えた券は署名が通らない");
            Check(r, error(ask("3v3", tok)) == "bad_request" && error(ask("1v1", "")) == "unauthorized",
                "ticket: 知らないモードは 400、トークンが無ければ 401");

            const AdminMatchCreated m = MakeCreated(31, 7800, 0, { alice, 0 });
            w.Run([m](Db& db) { LineupDb::Record(db, m, NowMs()); }).get();
            auto res = ask("1v1", tok);
            Check(r, res && res->status == 409 && error(res) == "in_match", "ticket: 試合中なら出さない（409 in_match）");
            w.Run([](Db& db) { LineupDb::Close(db, MakeClosed(31, 7800, 0)); }).get();
            Check(r, decode(ask("1v1", tok), t1), "ticket: 試合が終わったら、また出す");

            ctx.ticketKey = nullptr;
            Check(r, error(ask("1v1", tok)) == "tickets_off", "ticket: 鍵が無ければ出さない（503 tickets_off）");

            svr.stop();
            th.join();
            reader.CloseThisThread();
        }
        TestDb::Remove(path);
    }

    /// @brief ロビーが券を確かめる関数（B2c 2回目）：署名・モード・期限・形の版・信じる鍵
    void TestTicketCheck(Result& r)
    {
        SignKeyPair key;
        SignKeyFromSeed(DEV_TICKET_SEED, key);
        JoinTicket t;
        t.body.mode = 2;
        t.body.accountId = 7;
        t.body.expiresMs = NowMs() + JOIN_TICKET_LIFE_MS;
        SignJoinTicket(t, key);
        uint8_t keys[MAX_TRUSTED_TICKET_KEYS][crypto_sign_PUBLICKEYBYTES];
        const size_t n = CollectTrustedTicketKeys(keys, MAX_TRUSTED_TICKET_KEYS);
#ifdef _WIN32
        Check(r, n == PRODUCTION_TICKET_KEY_COUNT + 1 && std::memcmp(keys[n - 1], DEV_TICKET_PUBLIC_KEY, crypto_sign_PUBLICKEYBYTES) == 0,
            "check: Windows のロビーは本番の鍵と開発用の鍵を信じる");
#else
        Check(r, n == PRODUCTION_TICKET_KEY_COUNT, "check: EC2（Linux）のロビーは本番の鍵だけを信じる（開発用の種は公開しているため）");
#endif
        // ここからは、本番の鍵と開発用の鍵を並べた物で確かめる（試験の券は開発用の鍵で署名するので、どの OS でも同じに試せる）
        uint8_t both[2][crypto_sign_PUBLICKEYBYTES];
        std::memcpy(both[0], PRODUCTION_TICKET_KEYS[0], crypto_sign_PUBLICKEYBYTES);
        std::memcpy(both[1], DEV_TICKET_PUBLIC_KEY, crypto_sign_PUBLICKEYBYTES);
        Check(r, CheckJoinTicket(t, 2, NowMs(), both, 2) == nullptr, "check: 正しい券は通る");
        Check(r, CheckJoinTicket(t, 0, NowMs(), both, 2) != nullptr, "check: ほかのモードの券は通らない");
        Check(r, CheckJoinTicket(t, 2, t.body.expiresMs, both, 2) != nullptr, "check: 期限が来た券は通らない");
        Check(r, CheckJoinTicket(t, 2, NowMs(), both, 1) != nullptr, "check: 開発用の鍵の券は、本番の鍵だけでは通らない（EC2 のロビー）");
        JoinTicket other = t;
        other.body.format = JOIN_TICKET_FORMAT + 1;
        SignJoinTicket(other, key);
        Check(r, CheckJoinTicket(other, 2, NowMs(), both, 2) != nullptr, "check: 知らない形の版は通らない");
    }

    void TestLink(Result& r)
    {
        const std::string path = TestDb::NewPath("lineup_link");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            DbReader reader(path);
            const int64_t alice = NewAccount(w, reader, "Alice_01", "AliceA");
            LiveStore live;
            MetricsRecorder rec(w);
            Collector col(live, &rec, ".");
            col.SetLineups(&w);
            uint16_t port = 0;
            for (uint16_t p = 47980; p < 48000 && port == 0; ++p)
                if (col.Start(p)) port = p;
            Check(r, port != 0, "link: 集める係が空いているポートで待ち受けられる");
            if (port == 0) return;

            AdminLink mm;
            mm.Configure("[Test]", ServiceKind::MatchMaker, 7790, 7, 3, 0, "test", port);
            const AdminMatchCreated m = MakeCreated(41, 7800, 0, { alice, 0 });
            mm.SendAcked(AdminType::MatchCreated, m.sessionId, m.port, m);   // まだつながっていないので持っておく
            Check(r, mm.AckedCount() == 1, "link: 返事待ちの知らせを持つ");
            Check(r, WaitFor(4000.0, [&] { mm.Update(SteadyMs()); }, [&] { return mm.AckedCount() == 0; }),
                "link: つながったら送り、DB に書けたら返事が来て外れる");
            Check(r, Count(w, "SELECT count(*) FROM lineups WHERE session_id = 41") == 1, "link: 組んだ知らせが DB に残る");

            mm.SendAcked(AdminType::MatchCreated, m.sessionId, m.port, m);   // 返事が届かなかったときの送り直し
            mm.SendAcked(AdminType::MatchClosed, m.sessionId, m.port, MakeClosed(41, 7800, 0));
            Check(r, WaitFor(3000.0, [&] { mm.Update(SteadyMs()); }, [&] { return mm.AckedCount() == 0; }),
                "link: 同じ知らせの2回目と終わりの知らせにも返事が来る");
            Check(r, Count(w, "SELECT count(*) FROM lineups WHERE session_id = 41 AND status = 1") == 1 &&
                Count(w, "SELECT count(*) FROM lineup_seats WHERE session_id = 41") == 2,
                "link: 2回目は書き足さず、終わりの知らせで閉じる");

            // 組んだ知らせはマッチメイカーだけ。ゲームサーバーが送ったら切る
            AdminLink gs;
            gs.Configure("[Test]", ServiceKind::GameServer, 7800, 7, 3, 0, "test", port);
            WaitFor(3000.0, [&] { gs.Update(SteadyMs()); }, [&] { return gs.IsOpen(); });
            gs.SendAcked(AdminType::MatchCreated, 42, 7800, MakeCreated(42, 7800, 0, { 0, 0 }));
            Check(r, WaitFor(3000.0, [&] { gs.Update(SteadyMs()); }, [&] { return !gs.IsOpen(); }) &&
                Count(w, "SELECT count(*) FROM lineups WHERE session_id = 42") == 0,
                "link: マッチメイカーでない接続が組んだ知らせを送ったら切り、書かない");

            col.Stop();
            reader.CloseThisThread();
        }
        TestDb::Remove(path);
    }
}

void RunLineupTests(Test::Result& r)
{
    PlayerAuth::UseFastHashForTests(true);   // Argon2id を一番軽い強さで（試験の速さのため）
    LineupTest::TestDbRules(r);
    LineupTest::TestJoinTicket(r);
    LineupTest::TestTicketCheck(r);
    LineupTest::TestLink(r);
    PlayerAuth::UseFastHashForTests(false);
}