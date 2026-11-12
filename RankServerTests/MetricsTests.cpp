#include "Link/AdminLink.h"   // winsock2.h を先に読む
#include "AdminAuth.h"
#include "Collector.h"
#include "HostStats.h"
#include "HttpApi.h"
#include "LiveStore.h"
#include "MetricsApi.h"
#include "NginxStats.h"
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
 * @file MetricsTests.cpp
 * @brief サーバーの数字を集める仕組みの自己試験（管理と検知の段 M2a）。
 *        今の数字の置き場（LiveStore）・機械の数字・7791 の受け口（本当に待ち受けて AdminLink でつなぐ）・API。
 */
namespace MetricsTest
{
    using Test::Result;
    using Test::Check;
    using json = nlohmann::json;

    constexpr double MB = 1024.0 * 1024.0;

    AdminHello MakeHello(ServiceKind kind, uint16_t port, uint64_t instanceId)
    {
        AdminHello h{};
        h.kind = kind;
        h.port = port;
        h.instanceId = instanceId;
        h.startedMs = 1000;
        std::memcpy(h.build, "test", 4);
        return h;
    }

    AdminGameMetrics MakeGame(uint64_t cpuUs, uint16_t sessions)
    {
        AdminGameMetrics m{};
        m.proc.cpuUs = cpuUs;
        m.proc.rssBytes = (uint64_t)(50 * MB);
        m.loopHz = 60.0f;
        m.sessions = sessions;
        m.players = (uint16_t)(sessions * 2);
        m.accepting = 1;
        return m;
    }

    bool Near(double a, double b) { return std::fabs(a - b) < 0.01; }

    /// @brief 名前の値
    float Field(Metrics::Kind kind, const Metrics::Values& v, const char* name)
    {
        const auto& f = Metrics::Fields(kind);
        for (size_t i = 0; i < f.size(); ++i) if (f[i] == name) return v.v[i];
        return -1.0f;
    }

    const ServiceInfo* Find(const std::vector<ServiceInfo>& list, Metrics::Kind kind, uint16_t port)
    {
        for (const auto& s : list) if (s.kind == kind && s.port == port) return &s;
        return nullptr;
    }

    void TestFields(Result& r)
    {
        bool fits = true;
        for (int k = 0; k <= (int)Metrics::Kind::Relay; ++k)
            fits = fits && Metrics::Fields((Metrics::Kind)k).size() <= (size_t)Metrics::MAX_FIELDS;
        Check(r, fits, "metrics: どの種類も値の数が上限（MAX_FIELDS）以内");
        Metrics::Kind k;
        Check(r, Metrics::KindFromName("lobby", k) && k == Metrics::Kind::Lobby && !Metrics::KindFromName("database", k),
            "metrics: 種類の名前を読める（知らない名前は断る）");
        Check(r, Metrics::Fields(Metrics::Kind::GameServer)[0] == "cpu_pct" && Metrics::Fields(Metrics::Kind::Relay)[1] == "rss_mb",
            "metrics: サービスの値は cpu_pct・rss_mb から始まる");
    }

    void TestLiveStore(Result& r)
    {
        using K = Metrics::Kind;
        LiveStore s;
        const int64_t t0 = 1'000'000;
        s.OnHello(MakeHello(ServiceKind::GameServer, 7800, 11), t0);
        auto list = s.Services(t0);
        const ServiceInfo* gs = Find(list, K::GameServer, 7800);
        Check(r, gs && gs->state == "up" && gs->restarts == 0 && !gs->hasValues && gs->build == "test",
            "live: 名乗ったら「動いている」、まだ数字は無い");

        AdminGameMetrics m1 = MakeGame(0, 1), m2 = MakeGame(250'000, 2);
        Check(r, s.OnMetrics(ServiceKind::GameServer, 7800, 11, (const uint8_t*)&m1, sizeof(m1), t0 + 1000),
            "live: 正しい大きさの数字を受ける");
        s.OnMetrics(ServiceKind::GameServer, 7800, 11, (const uint8_t*)&m2, sizeof(m2), t0 + 2000);
        list = s.Services(t0 + 2000);
        gs = Find(list, K::GameServer, 7800);
        Check(r, gs && gs->hasValues && Near(Field(K::GameServer, gs->last, "cpu_pct"), 25.0),
            "live: CPU の使用率は、CPU 時間の差 ÷ 経った時間（1秒に 0.25 秒 = 25%）");
        Check(r, gs && Near(Field(K::GameServer, gs->last, "rss_mb"), 50.0) && Near(Field(K::GameServer, gs->last, "sessions"), 2.0),
            "live: メモリ（MB）と、種類ごとの数字が並びどおりに入る");

        Check(r, !s.OnMetrics(ServiceKind::GameServer, 7800, 11, (const uint8_t*)&m1, sizeof(m1) - 1, t0 + 2500),
            "live: 大きさの違う数字は断る（呼んだ側が切る）");
        AdminGameMetrics other = MakeGame(0, 9);
        s.OnMetrics(ServiceKind::GameServer, 7800, 99, (const uint8_t*)&other, sizeof(other), t0 + 2600);
        list = s.Services(t0 + 2600);
        gs = Find(list, K::GameServer, 7800);
        Check(r, gs && Near(Field(K::GameServer, gs->last, "sessions"), 2.0), "live: 別の起動の ID の数字（古い接続の残り）は使わない");

        list = s.Services(t0 + 2000 + LiveStore::DOWN_MS + 1);
        gs = Find(list, K::GameServer, 7800);
        Check(r, gs && gs->state == "down", "live: 3秒便りが無ければ「止まっている」");

        s.OnHello(MakeHello(ServiceKind::GameServer, 7800, 12), t0 + 9000);
        s.OnDisconnect(ServiceKind::GameServer, 7800, 11, t0 + 9001);   // 前のプロセスの接続が、後から切れた
        list = s.Services(t0 + 9002);
        gs = Find(list, K::GameServer, 7800);
        Check(r, gs && gs->state == "up" && gs->restarts == 1 && gs->sinceMs == t0 + 9000,
            "live: 起動の ID が変わったら起動し直したと数え、前のプロセスが切れても「動いている」のまま");

        s.OnDisconnect(ServiceKind::GameServer, 7800, 12, t0 + 9500);
        list = s.Services(t0 + 9600);
        gs = Find(list, K::GameServer, 7800);
        Check(r, gs && gs->state == "down", "live: 停止の合図なしに切れたら、3秒を待たずに「止まっている」");

        s.OnHello(MakeHello(ServiceKind::GameServer, 7800, 12), t0 + 10000);
        s.OnBye(ServiceKind::GameServer, 7800, 12, t0 + 11000);
        list = s.Services(t0 + 20000);
        gs = Find(list, K::GameServer, 7800);
        Check(r, gs && gs->state == "stopped" && gs->sinceMs == t0 + 11000 && gs->restarts == 1,
            "live: 停止の合図（Bye）で止めたら「止めた」（同じプロセスの名乗り直しは起動し直しに数えない）");

        Series h;
        Check(r, s.History(K::GameServer, 7800, 0, h) && h.t.size() == 2 && h.stepMs == 1000,
            "live: 毎秒の値の履歴を返す");
        Check(r, !s.History(K::GameServer, 7900, 0, h), "live: 知らないサービスの履歴は無い");
        AdminGameMetrics late = MakeGame(300'000, 3);
        s.OnHello(MakeHello(ServiceKind::GameServer, 7800, 13), t0 + LiveStore::KEEP_MS + 5000);
        s.OnMetrics(ServiceKind::GameServer, 7800, 13, (const uint8_t*)&late, sizeof(late), t0 + LiveStore::KEEP_MS + 5000);
        s.History(K::GameServer, 7800, 0, h);
        Check(r, h.t.size() == 1, "live: 1時間より古い毎秒の値は捨てる");

        AdminLobbyMetrics lm{};
        lm.waitCount = 2;
        lm.waitMs[0] = 1500;
        lm.waitMs[1] = 3000;
        s.OnHello(MakeHello(ServiceKind::Lobby, 7778, 21), t0);
        s.OnMetrics(ServiceKind::Lobby, 7778, 21, (const uint8_t*)&lm, sizeof(lm), t0 + 1000);
        const auto waits = s.LobbyWaits(0);
        Check(r, waits.size() == 2 && waits[1] == 3000, "live: ロビーの待ち時間を持つ");

        Metrics::Values hv;
        for (int i = 0; i < 8; ++i) hv.v[hv.n++] = (float)i;
        s.OnHost(hv, { 10.0f, 20.0f }, t0);
        const HostInfo hi = s.Host();
        Check(r, hi.hasValues && hi.cores.size() == 2 && Near(hi.last.v[2], 2.0), "live: 機械の今の値を持つ");
    }

    void TestHostStats(Result& r)
    {
        HostStats hs(".");
        Metrics::Values v;
        std::vector<float> cores;
        hs.Sample(v, cores);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        hs.Sample(v, cores);
        const auto K = Metrics::Kind::Host;
        Check(r, v.n == (int)Metrics::Fields(K).size(), "host: 値の数が並びと同じ");
        const float cpu = Field(K, v, "cpu_pct");
        Check(r, cpu >= 0.0f && cpu <= 100.0f, "host: CPU の使用率が 0〜100%");
        Check(r, Field(K, v, "mem_total_mb") > 0.0f && Field(K, v, "mem_used_mb") > 0.0f &&
            Field(K, v, "mem_used_mb") <= Field(K, v, "mem_total_mb"), "host: メモリの合計と使っている量が読める");
        Check(r, Field(K, v, "disk_total_mb") > 0.0f && Field(K, v, "disk_free_mb") <= Field(K, v, "disk_total_mb"),
            "host: ディスクの大きさと空きが読める");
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

    void TestCollector(Result& r)
    {
        LiveStore store;
        Collector col(store, nullptr, ".");   // DB には残さない（残す方は HistoryTests で見る）
        uint16_t port = 0;
        for (uint16_t p = 47910; p < 47930 && port == 0; ++p)
            if (col.Start(p)) port = p;
        Check(r, port != 0, "collector: 127.0.0.1 の空いているポートで待ち受けられる");
        if (port == 0) return;

        AdminLink link;
        link.Configure("[Test]", ServiceKind::Relay, 7810, 0, 0, 0, "test build", port);
        AdminRelayMetrics m{};
        m.sessions = 3;
        m.maxSessions = 64;
        m.bytesUp = 2048;
        double nextSend = 0.0;
        auto step = [&] {
            const double now = SteadyMs();
            link.Update(now);
            if (link.IsOpen() && now >= nextSend) { link.SendMetrics(m, now); nextSend = now + 100.0; }
            };
        auto relayUp = [&] {
            const auto list = store.Services(NowMs());
            const ServiceInfo* s = Find(list, Metrics::Kind::Relay, 7810);
            return s && s->state == "up" && s->hasValues && s->build == "test build";
            };
        Check(r, WaitFor(3000.0, step, relayUp), "collector: AdminLink の名乗りと数字が、今の数字の置き場に入る");
        {
            const auto list = store.Services(NowMs());
            const ServiceInfo* s = Find(list, Metrics::Kind::Relay, 7810);
            Check(r, s && Near(Field(Metrics::Kind::Relay, s->last, "kb_up"), 2.0) && Field(Metrics::Kind::Relay, s->last, "rss_mb") > 0.0f,
                "collector: 中継の数字と、プロセスのメモリ（ProcStats）が届く");
        }
        link.SendBye(SteadyMs());
        auto stopped = [&] {
            const auto list = store.Services(NowMs());
            const ServiceInfo* s = Find(list, Metrics::Kind::Relay, 7810);
            return s && s->state == "stopped";
            };
        Check(r, WaitFor(1000.0, [] {}, stopped), "collector: Bye を受けたら「止めた」");

        // 名乗る前に数字を送る・版の違う名乗り、の接続は切られる
        auto rejected = [&](uint8_t type, const void* body, size_t size) {
            TcpLink::Connector c;
            c.SetTarget("127.0.0.1", port);
            bool sent = false, closed = false;
            WaitFor(2000.0, [&] {
                const double now = SteadyMs();
                if (c.Update(now)) { c.Link().Send(type, body, size, now); sent = true; }
                if (sent && !c.Link().Poll(now, [](uint8_t, const uint8_t*, size_t) {})) closed = true;
                }, [&] { return closed; });
            return closed;
            };
        Check(r, rejected((uint8_t)AdminType::Metrics, &m, sizeof(m)), "collector: 名乗る前の数字を送った接続は切る");
        AdminHello bad = MakeHello(ServiceKind::Relay, 7811, 5);
        bad.linkVersion = ADMIN_LINK_VERSION + 1;
        Check(r, rejected((uint8_t)AdminType::Hello, &bad, sizeof(bad)), "collector: 版の違う名乗りは断って切る");
        Check(r, Find(store.Services(NowMs()), Metrics::Kind::Relay, 7811) == nullptr, "collector: 断った名乗りは置き場に入れない");

        col.Stop();
    }

    void TestApi(Result& r)
    {
        const std::string path = TestDb::NewPath("metrics");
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
                DbReader reader(path);

                LiveStore live;
                const int64_t now = NowMs();
                live.OnHello(MakeHello(ServiceKind::GameServer, 7800, 1), now - 2000);
                AdminGameMetrics g = MakeGame(0, 2);
                live.OnMetrics(ServiceKind::GameServer, 7800, 1, (const uint8_t*)&g, sizeof(g), now - 1000);
                live.OnHello(MakeHello(ServiceKind::Lobby, 7778, 2), now - 2000);
                AdminLobbyMetrics lm{};
                lm.queued[1] = 3;
                lm.waitCount = 1;
                lm.waitMs[0] = 4000;
                live.OnMetrics(ServiceKind::Lobby, 7778, 2, (const uint8_t*)&lm, sizeof(lm), now - 1000);

                HttpApi::Context ctx;
                ctx.reader = &reader;
                ctx.worker = &w;
                ctx.startedMs = now;
                ctx.version = "test";
                ctx.devNoCert = true;   // 機器の確かめは AdminTests で見る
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

                auto noLogin = cli.Get(api + "/summary/live");
                Check(r, noLogin && noLogin->status == 401, "api: ログインしていなければ数字は見せない（401）");

                auto sum = cli.Get(api + "/summary/live", auth);
                bool ok = false;
                if (sum && sum->status == 200)
                {
                    const json j = json::parse(sum->body, nullptr, false);
                    ok = !j.is_discarded() && j["services"].size() == 2 && j["totals"]["matches"] == 2 &&
                        j["totals"]["players"] == 4 && j["totals"]["queued"] == 3;
                }
                Check(r, ok, "api: /summary/live がサービスの生死と、試合数・人数・並びの合計を返す");

                auto gsl = cli.Get(api + "/gameservers/live", auth);
                ok = false;
                if (gsl && gsl->status == 200)
                {
                    const json j = json::parse(gsl->body, nullptr, false);
                    ok = !j.is_discarded() && j["services"].size() == 1 && j["services"][0]["values"]["loop_hz"] == 60 &&
                        j["services"][0]["state"] == "up";
                }
                Check(r, ok, "api: /gameservers/live がゲームサーバーだけを、名前つきの値で返す");

                auto lobby = cli.Get(api + "/lobby/live", auth);
                Check(r, lobby && lobby->status == 200 && lobby->body.find("\"p95_ms\":4000") != std::string::npos,
                    "api: /lobby/live が待ち時間の 95% の位置を返す");

                auto hist = cli.Get(api + "/services/gameserver/7800?range=1h", auth);
                ok = false;
                if (hist && hist->status == 200)
                {
                    const json j = json::parse(hist->body, nullptr, false);
                    ok = !j.is_discarded() && j["t"].size() == 1 && j["series"]["sessions"][0] == 2 && j["step_ms"] == 1000;
                }
                Check(r, ok, "api: /services/{種類}/{ポート}?range=1h が名前ごとの配列の履歴を返す");
                auto badRange = cli.Get(api + "/services/gameserver/7800?range=1y", auth);
                Check(r, badRange && badRange->status == 400, "api: 知らない範囲は 400");
                auto unknown = cli.Get(api + "/services/gameserver/7999", auth);
                Check(r, unknown && unknown->status == 404, "api: 知らないサービスは 404");
                auto badKind = cli.Get(api + "/services/database/80", auth);
                Check(r, badKind && badKind->status == 400, "api: 知らない種類は 400");

                svr.stop();
                th.join();
                reader.CloseThisThread();
        }
        TestDb::Remove(path);
    }

    /// @brief stub_status の文（試験用）
    std::string StubText(int active, int accepts, int requests, int writing, int waiting)
    {
        return "Active connections: " + std::to_string(active) + " \nserver accepts handled requests\n " +
            std::to_string(accepts) + " " + std::to_string(accepts) + " " + std::to_string(requests) +
            " \nReading: 0 Writing: " + std::to_string(writing) + " Waiting: " + std::to_string(waiting) + " \n";
    }

    void TestNginx(Result& r)
    {
        const auto K = Metrics::Kind::Nginx;
        NginxStats::Raw a, b;
        Check(r, NginxStats::Parse(StubText(3, 10, 25, 1, 2), a) && a.active == 3 && a.accepts == 10 && a.requests == 25 &&
            a.writing == 1 && a.waiting == 2, "nginx: stub_status の文を読める");
        Check(r, !NginxStats::Parse("<html>404 Not Found</html>", b), "nginx: 形の違う文は読まない");
        NginxStats::Parse(StubText(1, 14, 45, 1, 0), b);
        const Metrics::Values v = NginxStats::Compute(a, b, 2.0, true);
        Check(r, v.n == (int)Metrics::Fields(K).size() && Near(Field(K, v, "active"), 1.0) && Near(Field(K, v, "accepts_ps"), 2.0) &&
            Near(Field(K, v, "requests_ps"), 10.0), "nginx: 受けた接続と要求は、前の値との差から1秒あたりにする");
        Check(r, Near(Field(K, NginxStats::Compute(a, b, 2.0, false), "requests_ps"), 0.0) &&
            Near(Field(K, NginxStats::Compute(b, a, 2.0, true), "requests_ps"), 0.0),
            "nginx: 1回目と、nginx を起動し直して数が減ったときは 0");
        Check(r, !NginxStats("ftp://127.0.0.1/x").Valid() && !NginxStats("http://127.0.0.1:8081").Valid() &&
            NginxStats("http://127.0.0.1:8081/nginx_status").Valid(), "nginx: 読む相手の形（http:// と道）を確かめる");

        // 本当に HTTP で読む（試験だけの stub_status の口）
        httplib::Server svr;
        int requests = 25;
        svr.Get("/nginx_status", [&](const httplib::Request&, httplib::Response& res) {
            requests += 10;
            res.set_content(StubText(2, 10, requests, 1, 1), "text/plain");
            });
        const int port = svr.bind_to_any_port("127.0.0.1");
        std::thread th([&] { svr.listen_after_bind(); });
        svr.wait_until_ready();
        NginxStats ns("http://127.0.0.1:" + std::to_string(port) + "/nginx_status");
        Metrics::Values s1, s2;
        const bool ok1 = ns.Sample(s1);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const bool ok2 = ns.Sample(s2);
        Check(r, ok1 && ok2 && Near(Field(K, s2, "active"), 2.0) && Field(K, s2, "requests_ps") > 0.0f,
            "nginx: HTTP で読んで、2回目から要求の数が出る");
        svr.stop();
        th.join();
        NginxStats down("http://127.0.0.1:" + std::to_string(port) + "/nginx_status");
        Check(r, !down.Sample(s1), "nginx: 読めない（止まっている）ときは false");

        LiveStore st;
        st.OnNginx(v, 1000);
        Series h;
        Metrics::Kind k;
        Check(r, st.Nginx().hasValues && st.History(K, 0, 0, h) && h.t.size() == 1 && Metrics::KindFromName("nginx", k) && k == K,
            "nginx: 今の値と毎秒の値を持つ（種類の名前は nginx）");
    }
}

void RunMetricsTests(Test::Result& r)
{
    MetricsTest::TestFields(r);
    MetricsTest::TestLiveStore(r);
    MetricsTest::TestHostStats(r);
    MetricsTest::TestCollector(r);
    MetricsTest::TestApi(r);
    MetricsTest::TestNginx(r);
}