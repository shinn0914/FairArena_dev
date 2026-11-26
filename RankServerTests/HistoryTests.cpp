#include "Link/AdminLink.h"   // winsock2.h を先に読む
#include "AdminAuth.h"
#include "Collector.h"
#include "HttpApi.h"
#include "LiveStore.h"
#include "MetricsApi.h"
#include "MetricsDb.h"
#include "Pricing.h"
#include "Schema.h"
#include "TestDb.h"
#include "httplib.h"
#include "nlohmann/json.hpp"
#include "../GameServerTests/TestCheck.h"
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

/**
 * @file HistoryTests.cpp
 * @brief サーバーの数字を DB に残す仕組みの自己試験（管理と検知の段 M2b）。
 *        止まった・起動し直したの出来事、10 秒と 60 秒へのまとめ、古い行の削除、読み出し、履歴と出来事の API、
 *        サーバーから届く出来事（つながる前の分・多すぎる分・形の違う物）。
 */
namespace HistoryTest
{
    using Test::Result;
    using Test::Check;
    using json = nlohmann::json;
    using K = Metrics::Kind;

    bool Near(double a, double b) { return std::fabs(a - b) < 0.01; }

    AdminHello Hello(ServiceKind kind, uint16_t port, uint64_t instanceId)
    {
        AdminHello h{};
        h.kind = kind;
        h.port = port;
        h.instanceId = instanceId;
        return h;
    }

    /// @brief その種類の値の数だけ並べ、0 番目（cpu_pct）と i 番目に値を入れる
    Metrics::Values MakeValues(K kind, float cpu, int index = -1, float value = 0.0f)
    {
        Metrics::Values v;
        v.n = (int)Metrics::Fields(kind).size();
        v.v[0] = cpu;
        if (index >= 0) v.v[index] = value;
        return v;
    }

    /// @brief DB 係の仕事に、count(*) を1つ数えさせる
    int64_t Count(DbWorker& w, const char* sql)
    {
        return w.Run([sql](Db& db) { Stmt st = db.Prepare(sql); st.Step(); return st.Int64(0); }).get();
    }

    void TestLiveEvents(Result& r)
    {
        LiveStore s;
        const int64_t t0 = 1'000'000;
        s.OnHello(Hello(ServiceKind::GameServer, 7800, 1), t0);
        s.OnHello(Hello(ServiceKind::GameServer, 7800, 2), t0 + 1000);
        s.OnDisconnect(ServiceKind::GameServer, 7800, 2, t0 + 2000);
        s.OnHello(Hello(ServiceKind::GameServer, 7800, 2), t0 + 3000);
        s.Tick(t0 + 3000 + LiveStore::DOWN_MS);
        s.Tick(t0 + 3000 + LiveStore::DOWN_MS + 500);   // 2回目は出さない
        AdminGameMetrics m{};
        s.OnMetrics(ServiceKind::GameServer, 7800, 2, (const uint8_t*)&m, sizeof(m), t0 + 8000);
        s.OnBye(ServiceKind::GameServer, 7800, 2, t0 + 9000);
        s.Tick(t0 + 20000);   // 止めた後は「止まっている」にしない

        const auto ev = s.TakeEvents();
        std::string codes;
        for (const auto& e : ev) codes += e.code + " ";
        Check(r, codes == "service_up service_restart service_down service_back service_down service_back service_stopped ",
            "live: つながった・起動し直した・切れた・戻った・固まった・戻った・止めた、の出来事が順に出る");
        Check(r, ev.size() == 7 && ev[0].source == "gameserver:7800" && ev[1].level == EventLevel::WARN &&
            ev[2].level == EventLevel::ALERT && ev[4].level == EventLevel::ALERT && ev[6].level == EventLevel::INFO,
            "live: 出来事の送り元と重さ（起動し直しは注意、止まっているは警告）");
        Check(r, s.TakeEvents().empty(), "live: 取り出した出来事は消える");
    }

    void TestRanges(Result& r)
    {
        MetricsDb::Range x;
        Check(r, MetricsDb::ParseRange("6h", x) && x.res == 10 && x.bucketMs == 20000, "range: 6h は 10 秒の値を 20 秒ずつ（1080 点）");
        Check(r, MetricsDb::ParseRange("24h", x) && x.res == 10 && x.bucketMs == 60000, "range: 24h は 10 秒の値を 60 秒ずつ（1440 点）");
        Check(r, MetricsDb::ParseRange("7d", x) && x.res == 60 && x.bucketMs == 420000, "range: 7d は 60 秒の値を 7 分ずつ");
        Check(r, MetricsDb::ParseRange("30d", x) && x.res == 60 && x.bucketMs == 1800000, "range: 30d は 60 秒の値を 30 分ずつ");
        Check(r, !MetricsDb::ParseRange("1h", x) && !MetricsDb::ParseRange("1y", x), "range: 1h（メモリ）と知らない名前は DB の範囲ではない");

        Metrics::Values v = MakeValues(K::Relay, 1.5f, 10, 7.25f);
        const Metrics::Values back = MetricsDb::Unpack(MetricsDb::Pack(v));
        Check(r, back.n == v.n && back.v[0] == 1.5f && back.v[10] == 7.25f && MetricsDb::Pack(v).size() == (size_t)v.n * 4,
            "db: 値の並びを BLOB（float32 の並び）にして戻せる");
    }

    void TestRecorder(Result& r)
    {
        const std::string path = TestDb::NewPath("history");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            Check(r, Count(w, "SELECT count(*) FROM information_schema.tables WHERE table_schema = current_schema() AND table_name IN ('metrics', 'events', 'lobby_waits')") == 3,
                "schema: 版2 で metrics・events・lobby_waits の表ができる");

            MetricsRecorder rec(w);
            const int64_t t0 = 1'800'000'000'000;   // 60 秒の区切りちょうど
            for (int s = 0; s < 70; ++s)
                rec.Add(K::GameServer, 7800, t0 + s * 1000, MakeValues(K::GameServer, (float)s, 2, 60.0f));
            rec.AddWaits(7778, t0 + 5000, { 1000, 3000 });
            rec.AddEvent({ t0 + 1000, "rank", EventLevel::INFO, "test_info", "情報" });
            rec.AddEvent({ t0 + 2000, "rank", EventLevel::ALERT, "test_alert", "警告" });
            rec.Flush(t0 + 70000 + MetricsRecorder::GRACE_MS);   // 最後の 10 秒の区切り（60〜70 秒）も閉じる
            w.Run([](Db&) {}).get();   // 渡した書き込みが終わるのを待つ

            Check(r, Count(w, "SELECT count(*) FROM metrics WHERE kind = 1 AND port = 7800 AND res = 10") == 7,
                "recorder: 70 秒分の毎秒の値が、10 秒の区切り 7 行になる");
            Check(r, Count(w, "SELECT count(*) FROM metrics WHERE kind = 1 AND port = 7800 AND res = 60") == 1,
                "recorder: 60 秒の区切りは、終わった 1 行だけ（60〜120 秒はまだ途中）");

            Series s10, s60;
            w.Run([&](Db& db) {
                MetricsDb::LoadSeries(db, K::GameServer, 7800, MetricsDb::Range{ 10 * 60000, 10, 20000 }, t0 + 120000, s10);
                MetricsDb::LoadSeries(db, K::GameServer, 7800, MetricsDb::Range{ 10 * 60000, 60, 60000 }, t0 + 120000, s60);
                }).get();
                Check(r, s10.t.size() == 4 && s10.t[0] == t0 && s10.stepMs == 20000 && Near(s10.v[0].v[0], 9.5) && Near(s10.mx[0].v[0], 19.0),
                    "db: 10 秒の値を 20 秒ずつにまとめて読める（平均 9.5・最大 19）");
                Check(r, s60.t.size() == 1 && Near(s60.v[0].v[0], 29.5) && Near(s60.mx[0].v[0], 59.0) && Near(s60.v[0].v[2], 60.0),
                    "db: 60 秒の値（平均 29.5・最大 59、loop_hz は 60 のまま）");

                std::vector<EventRow> warnUp, all;
                std::vector<uint32_t> waits;
                MetricsDb::EventCounts ec;
                w.Run([&](Db& db) {
                    warnUp = MetricsDb::LoadEvents(db, 0, EventLevel::WARN, 10);
                    all = MetricsDb::LoadEvents(db, 0, EventLevel::INFO, 10);
                    waits = MetricsDb::LoadWaits(db, 0);
                    ec = MetricsDb::CountEvents(db, 0);
                    }).get();
                    Check(r, warnUp.size() == 1 && warnUp[0].code == "test_alert" && all.size() == 2 && all[0].code == "test_alert",
                        "db: 出来事を、重さで絞って新しい順に読める");
                    Check(r, ec.alert == 1 && ec.warn == 0, "db: 注意と警告の出来事を数えられる");
                    Check(r, waits.size() == 2, "db: ロビーの待ち時間を1人1行で読める");

                    // 古い行の削除（最初の Flush で消す）：3日前の 10 秒の値は消え、60 秒の値は残る
                    MetricsRecorder rec2(w);
                    const int64_t now = NowMs();
                    const int64_t old = now - 3 * MetricsDb::DAY_MS;
                    rec2.Add(K::Host, 0, old - old % 60000, MakeValues(K::Host, 5.0f));
                    rec2.Flush(now);
                    w.Run([](Db&) {}).get();
                    Check(r, Count(w, "SELECT count(*) FROM metrics WHERE kind = 0 AND res = 10") == 0 &&
                        Count(w, "SELECT count(*) FROM metrics WHERE kind = 0 AND res = 60") == 1,
                        "recorder: 2日より古い 10 秒の値は消し、30日までの 60 秒の値は残す");
                    double cpu = 0.0;
                    w.Run([&](Db& db) { cpu = MetricsDb::HostCpuAverage(db, 0); }).get();
                    Check(r, Near(cpu, 5.0), "db: 機械の CPU の平均を 60 秒の値から出せる");
        }
        TestDb::Remove(path);
    }

    void TestHistoryApi(Result& r)
    {
        const std::string path = TestDb::NewPath("history_api");
        {
            DbWorker w;
            w.Start(path);
            const std::string token = Crypto::ToHex(Crypto::RandomBytes(32));
            w.Run([&](Db& db) {
                Schema::Migrate(db);
                std::string hash;
                Crypto::PasswordHash("pw", hash, true);
                AdminAuth::CreateAdmin(db, "admin", hash, Crypto::RandomBytes(Crypto::TOTP_SECRET_BYTES), NowMs());
                AdminAuth::CreateToken(db, "tool", "admin", Crypto::Sha256(token), NowMs(), NowMs() + 86400000LL);
                }).get();

                // 5 分前からの 1 分間の値と、出来事・待ち時間を DB に入れておく
                MetricsRecorder rec(w);
                const int64_t now = NowMs();
                const int64_t base = now - now % 60000 - 5 * 60000;
                for (int s = 0; s < 60; ++s)
                {
                    rec.Add(K::GameServer, 7800, base + s * 1000, MakeValues(K::GameServer, 10.0f, 6, 2.0f));   // 6 番目は sessions
                    rec.Add(K::Host, 0, base + s * 1000, MakeValues(K::Host, 20.0f));
                }
                rec.AddEvent({ now - 1000, "gameserver:7800", EventLevel::WARN, "dropped_packets", "印違い=3" });
                rec.AddEvent({ now - 900, "gameserver:7800", EventLevel::INFO, "broken_text", "\xFF\xFE" });   // UTF-8 として壊れた文
                rec.AddWaits(7778, now - 1000, { 2000 });
                rec.FlushAll(now);
                w.Run([](Db&) {}).get();
                Check(r, Count(w, "SELECT count(*) FROM events WHERE code = 'broken_text' AND text = '\xEF\xBF\xBD\xEF\xBF\xBD'") == 1,
                    "event: UTF-8 として壊れた文は置き換えて DB に残す（ほかの数字と一緒に書ける）");

                DbReader reader(path);
                LiveStore live;
                HttpApi::Context ctx;
                ctx.reader = &reader;
                ctx.worker = &w;
                ctx.startedMs = now;
                ctx.version = "test";
                ctx.devNoCert = true;
                ctx.live = &live;

                httplib::Server svr;
                HttpApi::Configure(svr, 2);
                HttpApi::Register(svr, ctx);
                MetricsApi::Register(svr, ctx);
                const int port = svr.bind_to_any_port("127.0.0.1");
                std::thread th([&] { svr.listen_after_bind(); });
                svr.wait_until_ready();
                httplib::Client cli("127.0.0.1", port);
                cli.set_read_timeout(2, 0);
                const std::string api = HttpApi::PREFIX;
                const httplib::Headers auth{ { "Authorization", "Bearer " + token } };
                auto get = [&](const std::string& p) {
                    auto res = cli.Get(api + p, auth);
                    if (!res || res->status != 200) return json();
                    const json j = json::parse(res->body, nullptr, false);
                    return j.is_discarded() ? json() : j;
                    };

                json j = get("/services/gameserver/7800?range=6h");
                Check(r, j.is_object() && j["step_ms"] == 20000 && !j["t"].empty() && j["series"]["sessions"][0] == 2 &&
                    j["max"]["cpu_pct"][0] == 10, "api: 6h の履歴を DB から返す（平均と最大）");
                j = get("/services/gameserver/7999?range=24h");
                Check(r, j.is_object() && j["t"].empty(), "api: DB の範囲は、今つながっていないサービスでも 200（空）で返す");
                j = get("/host?range=7d");
                Check(r, j.is_object() && j["step_ms"] == 420000 && j["series"]["cpu_pct"][0] == 20, "api: 7d の機械の履歴を返す");
                j = get("/summary/live");
                Check(r, j.is_object() && j["cpu_24h_avg_pct"] == 20 && j["cpu_baseline_pct"] == 10 && j["events_24h"]["warn"] == 1,
                    "api: 概要に、24時間の平均 CPU とベースライン、注意と警告の数が出る");
                j = get("/events?range=24h&level=1");
                Check(r, j.is_object() && j["events"].size() == 1 && j["events"][0]["code"] == "dropped_packets",
                    "api: /events が出来事を重さで絞って返す");
                auto raw = cli.Get(api + "/events?range=1h", auth);
                Check(r, raw && raw->status == 200 && raw->body.find("broken_text") != std::string::npos,
                    "api: UTF-8 として壊れた文の出来事でも、置き換えて返す（500 にしない）");
                j = get("/lobby?range=24h");
                Check(r, j.is_object() && j["waits"]["count"] == 1 && j["waits"]["p50_ms"] == 2000, "api: /lobby が範囲の待ち時間を返す");
                auto bad = cli.Get(api + "/events?range=2h", auth);
                Check(r, bad && bad->status == 400, "api: 出来事の知らない範囲は 400");

                svr.stop();
                th.join();
                reader.CloseThisThread();
        }
        TestDb::Remove(path);
    }

    double SteadyMs()
    {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    }

    /// @brief cond が true になるまで、最長 ms だけ待つ（step を毎回呼ぶ）
    template<class Step, class Cond>
    bool WaitFor(double ms, Step step, Cond cond)
    {
        const double until = SteadyMs() + ms;
        while (SteadyMs() < until)
        {
            step();
            if (cond()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return cond();
    }

    void TestEventLink(Result& r)
    {
        const std::string path = TestDb::NewPath("events");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            LiveStore store;
            MetricsRecorder rec(w);
            Collector col(store, &rec, ".");
            uint16_t port = 0;
            for (uint16_t p = 47930; p < 47950 && port == 0; ++p)
                if (col.Start(p)) port = p;
            Check(r, port != 0, "event: 集める係が空いているポートで待ち受けられる");
            if (port == 0) return;

            AdminLink link;
            link.Configure("[Test]", ServiceKind::Lobby, 7778, 0, 0, 0, "test", port);
            link.SendEvent(1, "queued_event", "つながる前に起きた");   // まだつながっていないので溜める
            Check(r, WaitFor(3000.0, [&] { link.Update(SteadyMs()); }, [&] { return link.IsOpen(); }),
                "event: AdminLink がつながる");
            for (int i = 0; i < 60; ++i) link.SendEvent(0, "burst", "n=" + std::to_string(i));   // 1秒の上限（50）を超える
            WaitFor(1500.0, [&] { link.Update(SteadyMs()); }, [] { return false; });   // 1秒の区切りが過ぎるまで待つ

            AdminLink bad;
            bad.Configure("[Test]", ServiceKind::Relay, 7810, 0, 0, 0, "test", port);
            WaitFor(3000.0, [&] { bad.Update(SteadyMs()); }, [&] { return bad.IsOpen(); });
            bad.SendEvent(0, "Bad-Code", "大文字と - は種類の名前に使えない");
            Check(r, WaitFor(2000.0, [&] { bad.Update(SteadyMs()); }, [&] { return !bad.IsOpen(); }),
                "event: 種類の名前が正しくない出来事を送った接続は切る");
            col.Stop();   // 残りを DB 係に渡す
            w.Run([](Db&) {}).get();

            Check(r, Count(w, "SELECT count(*) FROM events WHERE code = 'queued_event' AND source = 'lobby:7778' AND level = 1") == 1,
                "event: つながる前に起きた出来事も、つながった後に届く（送り元はサーバーの種類とポート）");
            Check(r, Count(w, "SELECT count(*) FROM events WHERE code IN ('queued_event', 'burst')") == Collector::MAX_EVENTS_PER_SEC &&
                Count(w, "SELECT count(*) FROM events WHERE code = 'events_dropped' AND source = 'lobby:7778'") == 1,
                "event: 1秒に 50 件を超えた分は捨て、捨てた数を1件の注意にする");
            Check(r, Count(w, "SELECT count(*) FROM events WHERE code = 'service_up' AND source = 'lobby:7778'") == 1 &&
                Count(w, "SELECT count(*) FROM events WHERE code = 'service_down' AND source = 'relay:7810'") == 1,
                "event: つながった・切れた、の出来事も DB に残る");
            Check(r, Count(w, "SELECT count(*) FROM events WHERE code = 'Bad-Code'") == 0, "event: 形の違う出来事は残さない");
        }
        TestDb::Remove(path);
    }
    /// @brief 今月の費用の見積もり（A3）：月の区切り・料金の計算・機械の送った量の合計
    void TestCost(Result& r)
    {
        int days = 0;
        Check(r, Pricing::MonthStartUtc(1795514400LL * 1000, days) == 1793491200LL * 1000 && days == 30,
            "cost: 2026-11-24 10:00（UTC）の月の始まりは 11/1 0:00、30日");
        Check(r, Pricing::MonthStartUtc(1834185600LL * 1000, days) == 1832976000LL * 1000 && days == 29,
            "cost: 2028年2月はうるう年で29日");
        Check(r, Pricing::MonthStartUtc(1802217600LL * 1000, days) == 1801440000LL * 1000 && days == 28, "cost: 2027年2月は28日");

        const Pricing::Cost c = Pricing::Estimate(720, 720, 150, 15, 10);
        Check(r, Near(c.transfer, 5.7) && Near(c.ec2, 9.792) && Near(c.ipv4, 3.6) && Near(c.ebs, 0.768) && Near(c.cpu, 3.6) &&
            Near(c.total, 23.46), "cost: 30日・150GB・CPU 15% の内訳（転送は無料の 100GB を引く）");
        const Pricing::Cost f = Pricing::Estimate(24, 720, 20, 3, 10);
        Check(r, f.transfer == 0.0 && f.cpu == 0.0 && Near(f.ebs, 0.0256), "cost: 無料の 100GB とベースラインの内なら、転送と CPU は 0");

        const std::string path = TestDb::NewPath("cost");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            MetricsRecorder rec(w);
            const int64_t t0 = 1'800'000'000'000;   // 60 秒の区切りちょうど
            for (int s = 0; s < 120; ++s)
            {
                Metrics::Values v = MakeValues(K::Host, 5.0f, 6, 4.0f);   // 受け 4 KiB/s
                v.v[7] = 10.0f;                                          // 送り 10 KiB/s
                rec.Add(K::Host, 0, t0 + s * 1000, v);
            }
            rec.FlushAll(t0 + 120000);
            MetricsDb::HostTotals t;
            w.Run([&](Db& db) { t = MetricsDb::LoadHostTotals(db, t0); }).get();
            Check(r, t.seconds == 120 && t.firstMs == t0 && Near(t.txBytes, 10.0 * 1024 * 120) && Near(t.rxBytes, 4.0 * 1024 * 120) &&
                Near(t.cpuAvgPct, 5.0), "cost: 機械の送った・受けた量を 60 秒の値から足せる（KiB/s × 秒）");
            w.Run([&](Db& db) { t = MetricsDb::LoadHostTotals(db, t0 + 120000); }).get();
            Check(r, t.seconds == 0 && t.cpuAvgPct < 0, "cost: 値が無い月は 0（CPU は -1）");
        }
        TestDb::Remove(path);
    }
}

void RunHistoryTests(Test::Result& r)
{
    HistoryTest::TestLiveEvents(r);
    HistoryTest::TestRanges(r);
    HistoryTest::TestRecorder(r);
    HistoryTest::TestHistoryApi(r);
    HistoryTest::TestEventLink(r);
    HistoryTest::TestCost(r);
}