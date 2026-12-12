#include "Link/AdminLink.h"   // winsock2.h を先に読む
#include "AdminAuth.h"
#include "Collector.h"
#include "HttpApi.h"
#include "MatchApi.h"
#include "MatchDb.h"
#include "MatchStore.h"
#include "MetricsDb.h"
#include "Net/ReplayFile.h"
#include "ReplayDb.h"
#include "Schema.h"
#include "TestDb.h"
#include "httplib.h"
#include "nlohmann/json.hpp"
#include "../GameServerTests/TestCheck.h"
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>

/**
 * @file MatchTests.cpp
 * @brief 試合と回線と公平さの自己試験（管理と検知の段 M3）。
 *        今の試合の置き場（MatchStore）、終わった試合とつながりの出来事の DB（MatchDb、表の版3）、
 *        7791 の試合のメッセージ（版2。版1の名乗りも受ける）、API。
 *        検知（M4b）：表の版4、7791 の版3（版2の短い様子も受ける）、/detections。
 */
namespace MatchTest
{
    using Test::Result;
    using Test::Check;
    using json = nlohmann::json;

    bool Near(double a, double b) { return std::fabs(a - b) < 0.01; }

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

    int64_t Count(DbWorker& w, const char* sql)
    {
        return w.Run([sql](Db& db) { Stmt st = db.Prepare(sql); st.Step(); return st.Int64(0); }).get();
    }

    /// @brief 2人の試合の様子（席0は人、席1はボット）
    AdminMatchLive MakeLive(uint64_t sid, int64_t started, uint16_t rtt0)
    {
        AdminMatchLive m{};
        m.sessionId = sid;
        m.startedMs = started;
        m.mode = 0;
        m.seats = 2;
        m.round = 2;
        m.teamRounds[0] = 1;
        m.roundRemainS = 40;
        std::memcpy(m.map, "Ledge", 5);
        m.seat[0].team = 0;
        m.seat[0].alive = 1;
        m.seat[0].rttMs = rtt0;
        m.seat[0].flags = SEAT_STATS;
        m.seat[0].cInLoss10 = 25;
        m.seat[0].cFps10 = 1440;
        m.seat[1].team = 1;
        m.seat[1].alive = 1;
        m.seat[1].rttMs = 30;
        m.seat[1].flags = SEAT_BOT | SEAT_STATS;
        return m;
    }

    /// @brief 2人の試合の要約。席0は人（申告あり）、席1はボット（申告なし）
    AdminMatchSummary MakeSummary(uint64_t sid, int64_t ended, bool atdOn, uint16_t raw10, uint16_t eff10)
    {
        AdminMatchSummary s{};
        s.sessionId = sid;
        s.startedMs = ended - 300000;
        s.endedMs = ended;
        s.mode = 0;
        s.seats = 2;
        s.endReason = END_SCORE;
        s.winnerTeam = 0;
        s.rounds = 7;
        s.atdOn = atdOn ? 1 : 0;
        s.teamRounds[0] = 5;
        s.teamRounds[1] = 2;
        std::memcpy(s.map, "Ledge", 5);
        AdminSeatSummary& h = s.seat[0];
        h.team = 0;
        h.kills = 5;
        h.deaths = 2;
        h.rttAvgMs = 40;
        h.rttMaxMs = 90;
        h.upLossAvg10 = 25;      // 2.5%
        h.cInLossAvg10 = 10;     // 1.0%
        h.cJitterAvg10 = 33;     // 3.3ms
        h.cFpsAvg10 = 1440;
        h.cFpsMin10 = 600;
        h.statSeconds = 300;
        h.shots = 100;
        h.declared = 80;
        h.clamped = 2;
        h.viewDiff100 = 50;      // 0.5 tick
        h.viewAbs100 = 150;
        h.rewind[3] = 60;
        h.rewind[ADMIN_REWIND_BUCKETS - 1] = 1;
        h.judged = 10;
        h.aimErr100 = 120;       // 1.2 度
        h.drops = 1;
        h.reconnects = 1;
        AdminSeatSummary& b = s.seat[1];
        b.team = 1;
        b.flags = SEAT_BOT;
        b.shots = 50;
        b.rewind[5] = 50;
        b.judged = 30;
        b.aimErr100 = 200;
        s.pairCount = 1;
        s.pairs[0].a = 0;
        s.pairs[0].b = 1;
        s.pairs[0].ticks = 1000;
        s.pairs[0].rawDiff10 = raw10;
        s.pairs[0].effDiff10 = eff10;
        return s;
    }

    /// @brief 要約に検知を付ける（席0の人が pitch を3回で線を越え、詰め込み2回・速さの最大 1.102。席1のボットは詰め込み1回）
    void AddDetect(AdminMatchSummary& s)
    {
        s.detectRules.mode = DETECT_RECORD;
        s.detectRules.speedLimit1000 = 1050;
        s.detectRules.speedStrikeLimit = 2;
        s.detectRules.oldViewLimit = 3;
        s.detectRules.oldViewWindowS = 30;
        s.detect[0].counts[0] = 3;   // pitch
        s.detect[0].counts[6] = 2;   // stuffing
        s.detect[0].speedMax1000 = 1102;
        s.detect[0].oldViewMax = 1;
        s.detect[0].line = 1;        // pitch で越えた
        s.detect[1].counts[6] = 1;
        s.detect[1].speedMax1000 = 1001;
    }

    AdminDetection MakeDetection(uint64_t sid, int64_t ts, uint8_t seat, uint8_t kind, uint32_t count, uint8_t flags)
    {
        AdminDetection d{};
        d.ts = ts;
        d.sessionId = sid;
        d.seat = seat;
        d.kind = kind;
        d.stage = AdminDetectKind(kind).stage;
        d.flags = flags;
        d.mode = DETECT_RECORD;
        d.count = count;
        std::memcpy(d.detail, "tick=5 pitch=20000", 18);
        return d;
    }

    /// @brief 1人分の通信量（A1）。1対1 の PlayerInput と GameState を 60個ずつ、握手、引っ越しの申し出
    AdminSeatTraffic MakeTraffic(uint64_t sid, uint8_t seat)
    {
        AdminSeatTraffic t{};
        t.sessionId = sid;
        t.seat = seat;
        t.udpInDatagrams = 70;
        t.udpInBytes = 70 * 68;
        t.up[2] = { 60, 60 * 34 };      // PlayerInput 34B
        t.up[TRAFFIC_HANDSHAKE] = { 1, 35 };
        t.up[TRAFFIC_MIGRATE] = { 1, 56 };
        t.down[4] = { 60, 60 * 107 };   // GameState（1対1）107B
        t.down[TRAFFIC_HANDSHAKE] = { 1, 99 };
        return t;
    }

    void TestStore(Result& r)
    {
        MatchStore s;
        const int64_t t0 = 1'000'000;
        Check(r, s.OnLive(7800, MakeLive(11, t0 + 500, 40), t0 + 1000), "store: 新しい試合を足す");
        s.OnLive(7800, MakeLive(11, t0 + 500, 50), t0 + 2000);
        s.OnLive(7801, MakeLive(22, t0, 60), t0 + 2000);
        const auto list = s.List();
        Check(r, list.size() == 2 && list[0].live.sessionId == 22 && list[1].live.sessionId == 11,
            "store: 一覧は試合が始まった順");
        LiveMatchInfo info;
        std::vector<LivePoint> pts;
        Check(r, s.Detail(11, info, pts) && pts.size() == 2 && pts[1].seat[0].rttMs == 50 && info.live.seat[0].rttMs == 50 &&
            info.port == 7800, "store: 試合1つの最新の様子と、毎秒の推移");
        s.OnSummary(11);
        Check(r, !s.Detail(11, info, pts) && s.List().size() == 1, "store: 要約が届いた試合は一覧から外す");
        s.Tick(t0 + 2000 + MatchStore::STALE_MS + 1);
        Check(r, s.List().empty(), "store: 様子が届かなくなった試合は外す");

        MatchStore full;
        for (uint64_t i = 1; i <= MatchStore::MAX_MATCHES; ++i) full.OnLive(7800, MakeLive(i, t0, 10), t0);
        Check(r, !full.OnLive(7800, MakeLive(9999, t0, 10), t0) && full.List().size() == MatchStore::MAX_MATCHES,
            "store: 試合の数は上限まで（壊れたサーバーが ID を変え続けても増えすぎない）");
        size_t withSeries = 0;
        for (const auto& m : full.List()) if (m.hasSeries) ++withSeries;
        Check(r, withSeries == MatchStore::MAX_SERIES, "store: 推移を持つのは先に始まった 64 試合まで");
        Check(r, full.Detail(1, info, pts) && info.hasSeries && pts.size() == 1 &&
            full.Detail(MatchStore::MAX_SERIES + 1, info, pts) && !info.hasSeries && pts.empty(),
            "store: 推移を持たない試合も、最新の様子は読める");

        MatchStore longer;
        for (size_t k = 0; k < MatchStore::MAX_POINTS + 5; ++k) longer.OnLive(7800, MakeLive(5, t0, 10), t0 + (int64_t)k * 1000);
        longer.Detail(5, info, pts);
        Check(r, pts.size() == MatchStore::MAX_POINTS && pts[0].t == t0 + 5000, "store: 推移は上限の長さまで（古い点から捨てる）");
    }

    void TestDbRoundTrip(Result& r)
    {
        const std::string path = TestDb::NewPath("matches");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            Check(r, Count(w, "SELECT count(*) FROM information_schema.tables WHERE table_schema = current_schema() AND table_name IN "
                "('matches', 'match_players', 'match_atd_pairs', 'conn_events')") == 4,
                "schema: 版3 で matches・match_players・match_atd_pairs・conn_events の表ができる");

            const uint64_t bigSid = 0xF000000000000001ULL;   // 符号つきでは負になる値
            const MatchDb::MatchRow m = MatchDb::FromSummary(7800, MakeSummary(bigSid, 1'800'000'000'000, true, 300, 20));
            Check(r, m.map == "Ledge" && m.players.size() == 2 && Near(m.players[0].upLossPct, 2.5) &&
                Near(m.players[0].downLossPct, 1.0) && Near(m.players[0].jitterMs, 3.3) && Near(m.players[0].viewDiff, 0.5) &&
                Near(m.players[0].aimErrDeg, 1.2) && m.pairs.size() == 1 && Near(m.pairs[0].rawDiffMs, 30.0),
                "db: 要約の数を ms・%・tick・度に戻す");

            MetricsRecorder rec(w);
            rec.AddMatch(m);
            rec.AddMatch(m);   // つながり直したときの送り直し
            AdminConnEvent e{};
            e.ts = 1'800'000'000'000 - 1000;
            e.sessionId = bigSid;
            e.seat = 0;
            e.kind = CONN_MIGRATE;
            e.flags = CONN_IP_CHANGED;
            e.valueMs = 1200;
            rec.AddConn(MatchDb::FromConn(7800, e));
            rec.FlushAll(1'800'000'000'000);
            w.Run([](Db&) {}).get();
            Check(r, Count(w, "SELECT count(*) FROM matches") == 1 && Count(w, "SELECT count(*) FROM match_players") == 2,
                "db: 同じ試合は2回書いても1つ");

            w.Run([&](Db& db) {
                const auto list = MatchDb::List(db, 0, 10);
                Check(r, list.size() == 1 && list[0].sessionId == bigSid && list[0].players.size() == 2 &&
                    list[0].teamRounds[0] == 5 && list[0].teamRounds[1] == 2, "db: 一覧で読める（64bit のセッション ID も戻る）");
                MatchDb::MatchRow back;
                Check(r, !list.empty() && MatchDb::Load(db, list[0].id, back) && back.pairs.size() == 1 &&
                    back.players[0].rewind[3] == 60 && back.players[0].rewind[ADMIN_REWIND_BUCKETS - 1] == 1 &&
                    back.players[1].flags == SEAT_BOT && back.players[0].kills == 5,
                    "db: 試合1つを、人・巻き戻しの分かれ方・組まで読める");
                const auto conns = MatchDb::LoadConnsOf(db, bigSid, 7800);
                Check(r, conns.size() == 1 && conns[0].kind == CONN_MIGRATE && conns[0].valueMs == 1200 &&
                    conns[0].sessionId == bigSid, "db: 試合1つのつながりの出来事");
                Check(r, MatchDb::List(db, 1'800'000'000'001, 10).empty(), "db: 範囲より前に終わった試合は出さない");
                }).get();

                // 30日より前は消える（人と組も一緒に）
                w.Run([](Db& db) {
                    Transaction tx(db);
                    MatchDb::Purge(db, 1'800'000'000'001);
                    tx.Commit();
                    }).get();
                    Check(r, Count(w, "SELECT count(*) FROM matches") == 0 && Count(w, "SELECT count(*) FROM match_players") == 0 &&
                        Count(w, "SELECT count(*) FROM match_atd_pairs") == 0 && Count(w, "SELECT count(*) FROM conn_events") == 0,
                        "db: 古い試合を消すと、人・組・つながりの出来事も消える");
        }
        TestDb::Remove(path);
    }

    void TestFairness(Result& r)
    {
        const std::string path = TestDb::NewPath("fairness");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            MetricsRecorder rec(w);
            const int64_t now = 1'800'000'000'000;
            rec.AddMatch(MatchDb::FromSummary(7800, MakeSummary(1, now - 1000, true, 300, 20)));
            rec.AddMatch(MatchDb::FromSummary(7800, MakeSummary(2, now - 2000, true, 100, 0)));
            rec.AddMatch(MatchDb::FromSummary(7801, MakeSummary(3, now - 3000, false, 200, 200)));
            auto conn = [&](uint8_t kind, uint8_t flags, uint32_t v) {
                AdminConnEvent e{};
                e.ts = now - 500;
                e.sessionId = 1;
                e.kind = kind;
                e.flags = flags;
                e.valueMs = v;
                rec.AddConn(MatchDb::FromConn(7800, e));
                };
            conn(CONN_DROP, CONN_PAUSED, 45000);
            conn(CONN_BACK, 0, 3000);
            conn(CONN_BACK, 0, 9000);
            conn(CONN_MIGRATE, 0, 800);
            conn(CONN_OUT, 0, 0);
            rec.FlushAll(now);
            w.Run([](Db&) {}).get();

            w.Run([&](Db& db) {
                const MatchDb::Fairness f = MatchDb::LoadFairness(db, now - 10000);
                Check(r, f.matches == 3, "fairness: 範囲の中の試合の数");
                Check(r, f.atdOn.ticks == 2000 && Near(f.atdOn.rawDiffMs, 20.0) && Near(f.atdOn.effDiffMs, 1.0) &&
                    f.atdOff.ticks == 1000 && Near(f.atdOff.rawDiffMs, 20.0),
                    "fairness: ATD の前と後の差を、交戦 tick の重み付きで平均する（切った試合は別に数える）");
                Check(r, f.humans.players == 3 && f.humans.declared == 240 && Near(f.humans.diffAvg, 0.5) &&
                    f.humans.rewind[3] == 180 && f.bots.players == 3 && f.bots.declared == 0 && f.bots.rewind[5] == 150,
                    "fairness: ラグ補償は人とボットを分けて足す");
                Check(r, f.judged == 120 && Near(f.aimErrDeg, (1.2 * 30 + 2.0 * 90) / 120.0),
                    "fairness: 推測の向きの誤差は、採点した数の重み付きの平均");
                Check(r, f.netPlayers == 3 && Near(f.rttAvgMs, 40.0) && Near(f.upLossPct, 2.5) && Near(f.downLossPct, 1.0),
                    "fairness: 回線は人だけの平均");
                Check(r, MatchDb::LoadFairness(db, now - 1500).matches == 1, "fairness: 範囲で絞れる");

                const MatchDb::ConnStats c = MatchDb::LoadConnStats(db, now - 10000);
                Check(r, c.drops == 1 && c.dropsPaused == 1 && c.backs == 2 && c.outs == 1 && c.migrations == 1 &&
                    c.backP50Ms == 3000 && c.backMaxMs == 9000 && c.stallMaxMs == 800 && c.seats == 6 && c.relaySeats == 0,
                    "connections: 種類ごとの数・戻るまでの長さ・止まっていた長さ・中継の席");
                }).get();
        }
        TestDb::Remove(path);
    }

    void TestLink(Result& r)
    {
        const std::string path = TestDb::NewPath("match_link");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            LiveStore live;
            MatchStore matches;
            MetricsRecorder rec(w);
            Collector col(live, &rec, ".");
            col.SetMatchStore(&matches);
            uint16_t port = 0;
            for (uint16_t p = 47950; p < 47970 && port == 0; ++p)
                if (col.Start(p)) port = p;
            Check(r, port != 0, "link: 集める係が空いているポートで待ち受けられる");
            if (port == 0) return;

            AdminLink gs;
            gs.Configure("[Test]", ServiceKind::GameServer, 7800, 6, 3, 0, "test", port);
            AdminConnEvent e{};
            e.ts = NowMs();
            e.sessionId = 77;
            e.kind = CONN_DROP;
            e.valueMs = 45000;
            gs.SendRecord(AdminType::ConnEvent, e);   // まだつながっていないので溜める
            Check(r, WaitFor(3000.0, [&] { gs.Update(SteadyMs()); }, [&] { return gs.IsOpen(); }), "link: ゲームサーバーがつながる");
            gs.SendLive(AdminType::MatchLive, MakeLive(77, NowMs(), 40), SteadyMs());
            Check(r, WaitFor(2000.0, [&] { gs.Update(SteadyMs()); }, [&] { return matches.List().size() == 1; }),
                "link: 試合の様子が今の試合の置き場に入る");
            gs.SendRecord(AdminType::MatchSummary, MakeSummary(77, NowMs(), true, 100, 10));
            Check(r, WaitFor(2000.0, [&] { gs.Update(SteadyMs()); }, [&] { return matches.List().empty(); }),
                "link: 要約が届いたら、今の試合の置き場から外れる");
            gs.SendRecord(AdminType::MatchTraffic, MakeTraffic(77, 1));   // 要約の後に、1人分の通信量（版4、A1）
            WaitFor(300.0, [&] { gs.Update(SteadyMs()); }, [] { return false; });

            // 試合のメッセージはゲームサーバーだけ。ロビーが送ったら切る
            AdminLink lobby;
            lobby.Configure("[Test]", ServiceKind::Lobby, 7778, 6, 3, 0, "test", port);
            WaitFor(3000.0, [&] { lobby.Update(SteadyMs()); }, [&] { return lobby.IsOpen(); });
            lobby.SendLive(AdminType::MatchLive, MakeLive(88, NowMs(), 40), SteadyMs());
            Check(r, WaitFor(2000.0, [&] { lobby.Update(SteadyMs()); }, [&] { return !lobby.IsOpen(); }),
                "link: ゲームサーバーでない接続が試合の様子を送ったら切る");

            // 人数がありえない様子も切る
            AdminLink broken;
            broken.Configure("[Test]", ServiceKind::GameServer, 7801, 6, 3, 0, "test", port);
            WaitFor(3000.0, [&] { broken.Update(SteadyMs()); }, [&] { return broken.IsOpen(); });
            AdminMatchLive bad = MakeLive(99, NowMs(), 40);
            bad.seats = 9;
            broken.SendLive(AdminType::MatchLive, bad, SteadyMs());
            Check(r, WaitFor(2000.0, [&] { broken.Update(SteadyMs()); }, [&] { return !broken.IsOpen(); }),
                "link: 人数がありえない様子を送った接続は切る");

            // 版1の名乗り（試合のメッセージを知らない古いサーバー）も受ける
            TcpLink::Connector old;
            old.SetTarget("127.0.0.1", port);
            AdminHello h{};
            h.linkVersion = 1;
            h.kind = ServiceKind::Relay;
            h.port = 7812;
            h.instanceId = 3;
            bool sent = false;
            auto oldUp = [&] {
                for (const ServiceInfo& s : live.Services(NowMs()))
                    if (s.kind == Metrics::Kind::Relay && s.port == 7812) return true;
                return false;
                };
            Check(r, WaitFor(2000.0, [&] {
                const double now = SteadyMs();
                if (old.Update(now)) { old.Link().SendMsg((uint8_t)AdminType::Hello, h, now); sent = true; }
                if (sent) old.Link().Poll(now, [](uint8_t, const uint8_t*, size_t) {});
                }, oldUp), "link: 版1の名乗りも受ける（青緑の入れ替えで残る古いサーバー）");

            col.Stop();
            w.Run([](Db&) {}).get();
            Check(r, Count(w, "SELECT count(*) FROM matches WHERE session_id = 77 AND port = 7800") == 1 &&
                Count(w, "SELECT count(*) FROM match_players") == 2, "link: 要約が DB に残る");
            Check(r, Count(w, "SELECT count(*) FROM conn_events WHERE session_id = 77 AND kind = 1 AND value_ms = 45000") == 1,
                "link: つながる前に起きたつながりの出来事も、つながった後に届いて DB に残る");
            Check(r, Count(w, "SELECT count(*) FROM match_traffic WHERE seat = 1") == 1, "link: 通信量が DB に残る（A1）");
        }
        TestDb::Remove(path);
    }

    void TestDetectDb(Result& r)
    {
        const std::string path = TestDb::NewPath("detect");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            Check(r, Count(w, "SELECT count(*) FROM information_schema.tables WHERE table_schema = current_schema() AND table_name = 'detections'") == 1 &&
                Count(w, "SELECT count(*) FROM information_schema.columns WHERE table_schema = current_schema() AND table_name = 'match_players' AND column_name IN "
                    "('detect_counts', 'speed_max', 'old_view_max', 'detect_line')") == 4,
                "schema: 版4 で detections の表と、match_players の検知の列ができる");

            const int64_t now = 1'800'000'000'000;
            AdminMatchSummary on = MakeSummary(1, now - 1000, true, 100, 10);
            AddDetect(on);
            const MatchDb::MatchRow m = MatchDb::FromSummary(7800, on);
            Check(r, m.players[0].detected && m.players[0].detect[0] == 3 && Near(m.players[0].speedMax, 1.102) &&
                m.players[0].detectLine == 1 && m.players[1].detected, "detect db: 要約の検知を読む（速さは倍に戻す）");
            Check(r, !MatchDb::FromSummary(7800, MakeSummary(2, now, true, 100, 10)).players[0].detected,
                "detect db: 検知のモードが off（版2のサーバーも）なら、数えていない扱い");

            MetricsRecorder rec(w);
            rec.AddMatch(m);
            rec.AddMatch(MatchDb::FromSummary(7800, MakeSummary(2, now - 2000, true, 100, 10)));   // 数えていない試合
            rec.AddDetection(MatchDb::FromDetection(7800, MakeDetection(1, now - 5000, 0, 0, 1, 0)));
            rec.AddDetection(MatchDb::FromDetection(7800, MakeDetection(1, now - 4000, 0, 0, 2, DETECT_LINE)));
            rec.AddDetection(MatchDb::FromDetection(7801, MakeDetection(9, now - 3000, 1, 4, 1, 0)));   // まだ終わっていない試合
            rec.FlushAll(now);
            w.Run([](Db&) {}).get();

            w.Run([&](Db& db) {
                const auto all = MatchDb::LoadDetections(db, 0, 10);
                Check(r, all.size() == 3 && all[0].sessionId == 9 && all[0].matchId == 0 && all[0].kind == 4 && all[0].stage == 2 &&
                    all[2].matchId > 0 && all[2].detail == "tick=5 pitch=20000", "detect db: 一覧は新しい順（終わった試合なら番号も付く）");
                const auto of = MatchDb::LoadDetectionsOf(db, 1, 0);
                Check(r, of.size() == 2 && of[0].count == 1 && (of[1].flags & DETECT_LINE) != 0, "detect db: 1人の検知は古い順");
                int64_t mid = 0;
                MatchDb::PlayerRow p;
                Check(r, MatchDb::LoadPlayerOf(db, 1, 0, mid, p) && mid > 0 && p.detected && p.detect[6] == 2 && p.detectLine == 1 &&
                    p.oldViewMax == 1 && Near(p.speedMax, 1.102), "detect db: 終わった試合の1人の検知を、セッションと席で読める");
                Check(r, MatchDb::LoadPlayerOf(db, 2, 0, mid, p) && !p.detected, "detect db: 数えていない席は NULL のまま、数えていない扱いで読める");
                Check(r, !MatchDb::LoadPlayerOf(db, 9, 1, mid, p), "detect db: 終わっていない試合の席は無い");
                const MatchDb::DetectStats s = MatchDb::LoadDetectStats(db, 0);
                Check(r, s.matches == 2 && s.humans.seats == 1 && s.humans.seatsWith[0] == 1 && s.humans.counts[0] == 3 &&
                    s.humans.lines[0] == 1 && s.bots.seats == 1 && s.bots.seatsWith[0] == 0 && s.bots.seatsWith[6] == 1 &&
                    Near(s.humans.speedMax, 1.102) && s.humans.oldViewMax == 1, "detect db: まとめは人とボットを分け、数えていない席は入れない");
                }).get();

                w.Run([](Db& db) {
                    Transaction tx(db);
                    MatchDb::Purge(db, 1'800'000'000'001);
                    tx.Commit();
                    }).get();
                    Check(r, Count(w, "SELECT count(*) FROM detections") == 0, "detect db: 古い検知も消える");
        }
        TestDb::Remove(path);
    }

    void TestTrafficDb(Result& r)
    {
        const std::string path = TestDb::NewPath("traffic");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            Check(r, Count(w, "SELECT count(*) FROM information_schema.tables WHERE table_schema = current_schema() AND table_name = 'match_traffic'") == 1,
                "schema: 版5 で match_traffic の表ができる");

            const MatchDb::TrafficLayers gs = MatchDb::Layers(4, { 60, 60 * 107 });
            Check(r, gs.count == 60 && gs.plain == 60 * 107 && gs.sealed == 60 * 131 && gs.enet == 60 * 141 && gs.wire == 60 * 169,
                "traffic: GameState（1対1）は 107 → 131 → 141 → 169B");
            const MatchDb::TrafficLayers hs = MatchDb::Layers(TRAFFIC_HANDSHAKE, { 1, 99 });
            const MatchDb::TrafficLayers mg = MatchDb::Layers(TRAFFIC_MIGRATE, { 1, 32 });
            Check(r, hs.sealed == 99 && hs.wire == 99 + 10 + 28 && mg.enet == 32 && mg.wire == 32 + 28,
                "traffic: 握手は暗号化しない・引っ越しは ENet も通らない");

            const int64_t now = 1'800'000'000'000;
            MetricsRecorder rec(w);
            rec.AddMatch(MatchDb::FromSummary(7800, MakeSummary(5, now - 1000, true, 100, 10)));
            rec.AddTraffic(MatchDb::FromTraffic(7800, MakeTraffic(5, 0)));
            rec.AddTraffic(MatchDb::FromTraffic(7800, MakeTraffic(5, 1)));
            rec.AddTraffic(MatchDb::FromTraffic(7801, MakeTraffic(5, 0)));   // 別のゲームサーバーの、要約の無い試合
            AdminMatchSummary closed = MakeSummary(6, now - 2000, true, 100, 10);
            closed.endReason = END_CLOSED;   // 結果なしで閉じた試合。残すが、モードごとのまとめには入れない
            rec.AddMatch(MatchDb::FromSummary(7800, closed));
            rec.AddTraffic(MatchDb::FromTraffic(7800, MakeTraffic(6, 0)));
            rec.FlushAll(now);
            w.Run([](Db&) {}).get();
            Check(r, Count(w, "SELECT count(*) FROM match_traffic") == 3, "traffic: 要約のある試合の分だけ残る");

            w.Run([&](Db& db) {
                int64_t mid = 0;
                {
                    Stmt st = db.Prepare("SELECT id FROM matches WHERE session_id = 5");
                    if (st.Step()) mid = st.Int64(0);
                }
                const auto rows = MatchDb::LoadTrafficOf(db, mid);
                Check(r, rows.size() == 2 && rows[1].seat == 1 && rows[0].udpInCount == 70 && rows[0].up[2].count == 60 &&
                    rows[0].up[2].bytes == 60 * 34 && rows[0].down[4].bytes == 60 * 107 && rows[0].up[TRAFFIC_MIGRATE].bytes == 56,
                    "traffic: 席ごとに、種類ごとの回数と中身を読める");
                const MatchDb::TrafficStats s = MatchDb::LoadTrafficStats(db, 0);
                const int64_t upWire = 60 * 96 + (35 + 10 + 28) + (56 + 28);
                const int64_t downWire = 60 * 169 + (99 + 10 + 28);
                Check(r, s.modes[0].matches == 1 && s.modes[0].seats == 2 && Near(s.modes[0].seatSeconds, 600.0) &&
                    s.modes[0].upWire == 2 * upWire && s.modes[0].downWire == 2 * downWire && s.modes[2].matches == 0,
                    "traffic: モードごとのまとめは、回線を流れる大きさの見積もりを足す");
                }).get();

                w.Run([now](Db& db) {
                    Transaction tx(db);
                    MatchDb::Purge(db, now + 1);
                    tx.Commit();
                    }).get();
                    Check(r, Count(w, "SELECT count(*) FROM match_traffic") == 0, "traffic: 試合を消すと通信量も消える");
        }
        TestDb::Remove(path);
    }

    void TestDetectLink(Result& r)
    {
        const std::string path = TestDb::NewPath("detect_link");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            LiveStore live;
            MatchStore matches;
            MetricsRecorder rec(w);
            Collector col(live, &rec, ".");
            col.SetMatchStore(&matches);
            uint16_t port = 0;
            for (uint16_t p = 47970; p < 47990 && port == 0; ++p)
                if (col.Start(p)) port = p;
            Check(r, port != 0, "detect link: 集める係が空いているポートで待ち受けられる");
            if (port == 0) return;

            // 版3のゲームサーバー：つながる前に起きた検知も溜めて送り、試合の様子の後ろの検知の数も届く
            AdminLink gs;
            gs.Configure("[Test]", ServiceKind::GameServer, 7800, 6, 3, 0, "test", port);
            gs.SendRecord(AdminType::Detection, MakeDetection(55, NowMs(), 0, 0, 1, DETECT_LINE));
            Check(r, WaitFor(3000.0, [&] { gs.Update(SteadyMs()); }, [&] { return gs.IsOpen(); }), "detect link: ゲームサーバーがつながる");
            AdminMatchLive m = MakeLive(55, NowMs(), 40);
            m.detectRules.mode = DETECT_RECORD;
            m.detect[0].counts[0] = 7;
            gs.SendLive(AdminType::MatchLive, m, SteadyMs());
            LiveMatchInfo info;
            std::vector<LivePoint> pts;
            Check(r, WaitFor(2000.0, [&] { gs.Update(SteadyMs()); }, [&] { return matches.Detail(55, info, pts); }) &&
                info.live.detect[0].counts[0] == 7 && info.live.detectRules.mode == DETECT_RECORD,
                "detect link: 試合の様子の後ろの検知の数が届く");

            // 種類がありえない検知を送った接続は切る
            AdminDetection bad = MakeDetection(55, NowMs(), 0, 0, 1, 0);
            bad.kind = ADMIN_DETECT_KINDS;
            gs.SendRecord(AdminType::Detection, bad);
            Check(r, WaitFor(2000.0, [&] { gs.Update(SteadyMs()); }, [&] { return !gs.IsOpen(); }),
                "detect link: 種類がありえない検知を送った接続は切る");

            // 版2のゲームサーバー（青緑の入れ替えで残る古い組）は、検知の分の無い短い様子を送る。版3と名乗って短いのは切る
            TcpLink::Connector v2, v3;
            AdminHello h2{};
            h2.linkVersion = 2;
            h2.kind = ServiceKind::GameServer;
            h2.port = 7802;
            h2.instanceId = 2;
            AdminHello h3 = h2;
            h3.linkVersion = 3;
            h3.port = 7803;
            h3.instanceId = 3;
            const AdminMatchLive l2 = MakeLive(66, NowMs(), 40), l3 = MakeLive(77, NowMs(), 40);
            v2.SetTarget("127.0.0.1", port);
            v3.SetTarget("127.0.0.1", port);
            bool sent2 = false, sent3 = false;
            auto step = [&] {
                const double now = SteadyMs();
                if (!sent2 && v2.Update(now))
                {
                    v2.Link().SendMsg((uint8_t)AdminType::Hello, h2, now);
                    v2.Link().Send((uint8_t)AdminType::MatchLive, &l2, ADMIN_MATCH_LIVE_V2, now);
                    sent2 = true;
                }
                if (!sent3 && v3.Update(now))
                {
                    v3.Link().SendMsg((uint8_t)AdminType::Hello, h3, now);
                    v3.Link().Send((uint8_t)AdminType::MatchLive, &l3, ADMIN_MATCH_LIVE_V2, now);
                    sent3 = true;
                }
                if (sent2) v2.Link().Poll(now, [](uint8_t, const uint8_t*, size_t) {});
                if (sent3) v3.Link().Poll(now, [](uint8_t, const uint8_t*, size_t) {});
                };
            Check(r, WaitFor(3000.0, step, [&] { return matches.Detail(66, info, pts); }) &&
                info.live.detectRules.mode == DETECT_OFF && info.live.seat[0].rttMs == 40,
                "detect link: 版2のゲームサーバーの、検知の分の無い様子も受ける（検知は数えていない扱い）");
            Check(r, WaitFor(3000.0, step, [&] { return sent3 && !v3.Link().IsOpen(); }) && !matches.Detail(77, info, pts),
                "detect link: 版3と名乗って、検知の分の無い様子を送ったら切る");

            col.Stop();
            w.Run([](Db&) {}).get();
            Check(r, Count(w, "SELECT count(*) FROM detections WHERE session_id = 55 AND flags = 1 AND kind = 0") == 1 &&
                Count(w, "SELECT count(*) FROM detections") == 1, "detect link: 検知が DB に残る（ありえない物は残さない）");
        }
        TestDb::Remove(path);
    }

    void TestApi(Result& r)
    {
        const std::string path = TestDb::NewPath("match_api");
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
                const int64_t now = NowMs();
                const uint64_t bigSid = 18446744073709551000ULL;   // JavaScript の数では正しく持てない大きさ
                MetricsRecorder rec(w);
                AdminMatchSummary sum = MakeSummary(bigSid, now - 1000, true, 300, 20);
                AddDetect(sum);
                rec.AddMatch(MatchDb::FromSummary(7800, sum));
                rec.AddDetection(MatchDb::FromDetection(7800, MakeDetection(bigSid, now - 3000, 0, 0, 2, DETECT_LINE)));
                AdminConnEvent e{};
                e.ts = now - 2000;
                e.sessionId = bigSid;
                e.kind = CONN_BACK;
                e.flags = CONN_QUICK;   // サーバーが気づく前に戻った
                e.valueMs = 4000;
                rec.AddConn(MatchDb::FromConn(7800, e));
                rec.FlushAll(now);
                w.Run([](Db&) {}).get();

                // リプレイ（R4）：置き場所に1つ置き、DB に行を書く（席0が線を越えたので確かめ待ち）
                const std::filesystem::path replayDir = std::filesystem::temp_directory_path() / ("fa_admin_replay_" + Crypto::ToHex(Crypto::RandomBytes(4)));
                std::filesystem::create_directories(replayDir);
                const std::string replayData = "FARP admin replay (detections stay in)";
                const Crypto::Bytes replaySha = Crypto::Sha256(replayData);
                const std::string replayFile = Replay::FileName(bigSid, 7800);
                {
                    std::ofstream out(replayDir / replayFile, std::ios::binary);
                    out << replayData;
                }
                w.Run([&](Db& db) {
                    ReplayDb::Insert(db, ReplayDb::FromSummary(MatchDb::FromSummary(7800, sum), (uint32_t)replayData.size(), replaySha.data()), bigSid, 7800);
                    }).get();

                MatchStore matches;
                matches.OnLive(7801, MakeLive(bigSid - 1, now - 60000, 40), now - 1000);
                AdminMatchLive lv = MakeLive(bigSid - 1, now - 60000, 45);
                lv.detectRules.mode = DETECT_RECORD;
                lv.detectRules.speedStrikeLimit = 2;
                lv.detect[0].speedStrikes = 1;
                lv.detect[0].speedLast1000 = 1080;
                matches.OnLive(7801, lv, now);

                DbReader reader(path);
                LiveStore live;
                HttpApi::Context ctx;
                ctx.reader = &reader;
                ctx.worker = &w;
                ctx.startedMs = now;
                ctx.version = "test";
                ctx.devNoCert = true;
                ctx.live = &live;
                ctx.matches = &matches;
                ctx.replayDir = replayDir.string();

                httplib::Server svr;
                HttpApi::Configure(svr, 2);
                HttpApi::Register(svr, ctx);
                MatchApi::Register(svr, ctx);
                const int port = svr.bind_to_any_port("127.0.0.1");
                std::thread th([&] { svr.listen_after_bind(); });
                svr.wait_until_ready();
                httplib::Client cli("127.0.0.1", port);
                cli.set_read_timeout(2, 0);
                const std::string api = HttpApi::PREFIX;
                const httplib::Headers auth{ { "Authorization", "Bearer " + token } };
                auto get = [&](const std::string& p, int& status) {
                    auto res = cli.Get(api + p, auth);
                    status = res ? res->status : 0;
                    return res ? json::parse(res->body, nullptr, false) : json();
                    };
                int st = 0;

                auto noLogin = cli.Get(api + "/matches/live");
                Check(r, noLogin && noLogin->status == 401, "api: 試合の API はログインが要る");

                json j = get("/matches/live", st);
                Check(r, st == 200 && j["matches"].size() == 1 && j["matches"][0]["session"] == std::to_string(bigSid - 1) &&
                    j["matches"][0]["history"] == true && j["full"] == false && j["limits"]["history"] == 64 &&
                    j["matches"][0]["mode"] == "duel" && j["matches"][0]["map"] == "Ledge" && j["matches"][0]["team_rounds"].size() == 2 &&
                    j["matches"][0]["seats"][1]["bot"] == true && j["matches"][0]["seats"][0]["client"]["down_loss_pct"] == 2.5,
                    "api: 今の試合の一覧（セッションは文字列、ボットの印、申告の値）");

                j = get("/matches/live/" + std::to_string(bigSid - 1), st);
                Check(r, st == 200 && j["series"]["t"].size() == 2 && j["series"]["seats"][0]["rtt_ms"][1] == 45 &&
                    j["series"]["seats"][1]["fps"][0] == 0.0, "api: 今の試合1つの推移");
                get("/matches/live/123", st);
                Check(r, st == 404, "api: 無い試合は 404");
                get("/matches/live/12x", st);
                Check(r, st == 400, "api: セッション ID が数字でなければ 400");

                j = get("/matches?range=1h", st);
                Check(r, st == 200 && j["matches"].size() == 1 && j["matches"][0]["session"] == std::to_string(bigSid) &&
                    j["matches"][0]["winner_team"] == 0 && j["matches"][0]["end_reason"] == "score" &&
                    j["matches"][0]["players"][0]["down_loss_pct"] == 1.0 && j["matches"][0]["players"][1]["fps_avg"].is_null(),
                    "api: 終わった試合の一覧（申告の無い人は null）");
                const int64_t id = j["matches"].size() == 1 ? j["matches"][0]["id"].get<int64_t>() : 0;
                j = get("/matches/" + std::to_string(id), st);
                Check(r, st == 200 && j["pairs"].size() == 1 && j["pairs"][0]["raw_diff_ms"] == 30.0 &&
                    j["players"][0]["view"]["rewind"][3] == 60 && j["connections"].size() == 1 && j["connections"][0]["kind"] == "back" &&
                    j["connections"][0]["quick"] == true && j["connections"][0]["paused"] == false &&
                    j["connections"][0]["left"] == false && j["connections"][0]["until_end"] == false,
                    "api: 終わった試合1つ（組・巻き戻しの分かれ方・つながりの出来事。版7の印もある）");
                get("/matches/999999", st);
                Check(r, st == 404, "api: 無い番号の試合は 404");

                j = get("/fairness?range=24h", st);
                Check(r, st == 200 && j["matches"] == 1 && j["atd"]["on"]["raw_diff_ms"] == 30.0 && j["atd"]["on"]["eff_diff_ms"] == 2.0 &&
                    j["view"]["humans"]["declared"] == 80, "api: 回線と公平さのまとめ");
                j = get("/connections?range=24h", st);
                Check(r, st == 200 && j["stats"]["backs"] == 1 && j["stats"]["back_p50_ms"] == 4000 && j["events"].size() == 1 &&
                    j["events"][0]["session"] == std::to_string(bigSid), "api: つながりの出来事のまとめと一覧");
                get("/fairness?range=2y", st);
                Check(r, st == 400, "api: 知らない範囲は 400");

                // 検知（M4b）
                j = get("/detections?range=24h", st);
                Check(r, st == 200 && j["stats"]["matches"] == 1 && j["stats"]["humans"]["seats"] == 1 &&
                    j["stats"]["humans"]["kinds"][0]["kind"] == "pitch" && j["stats"]["humans"]["kinds"][0]["lines"] == 1 &&
                    j["stats"]["bots"]["kinds"][6]["seats"] == 1 && j["detections"].size() == 1 &&
                    j["detections"][0]["session"] == std::to_string(bigSid) && j["detections"][0]["line"] == true &&
                    j["detections"][0]["match"] == id && j["detections"][0]["kind"] == "pitch", "api: 検知のまとめと一覧");
                j = get("/detections/" + std::to_string(bigSid) + "/0", st);
                Check(r, st == 200 && j["match"]["id"] == id && j["match"]["detect"]["counts"]["pitch"] == 3 &&
                    j["match"]["detect"]["line"] == "pitch" && j["match"]["detect"]["speed_max"] == 1.102 && j["live"].is_null() &&
                    j["detections"].size() == 1, "api: 終わった試合の1人の検知");
                j = get("/detections/" + std::to_string(bigSid - 1) + "/0", st);
                Check(r, st == 200 && j["live"]["rules"]["mode"] == "record" && j["live"]["rules"]["speed_strike_limit"] == 2 &&
                    j["live"]["detect"]["speed_strikes"] == 1 && j["live"]["detect"]["speed_last"] == 1.08 && j["match"].is_null(),
                    "api: 今の試合の1人の検知（線までの近さ）");
                get("/detections/" + std::to_string(bigSid) + "/9", st);
                Check(r, st == 400, "api: ありえない席は 400");
                get("/detections/123/0", st);
                Check(r, st == 404, "api: 何も無い試合は 404");
                j = get("/matches/live", st);
                Check(r, j["matches"][0]["detect"]["mode"] == "record" && j["matches"][0]["seats"][0]["detect"]["speed_strikes"] == 1 &&
                    j["matches"][0]["seats"][1]["detect"]["line"].is_null(), "api: 今の試合の一覧にも検知が出る");
                j = get("/matches/" + std::to_string(id), st);
                Check(r, j["players"][0]["detect"]["counts"]["stuffing"] == 2 && j["players"][1]["detect"]["line"].is_null(),
                    "api: 終わった試合にも検知が出る");

                // リプレイ（R4）：試合と検知の中身に置き場所の様子、管理者はそのままのファイルを落とせる
                Check(r, j["replay"]["file"] == replayFile && j["replay"]["bytes"] == (int64_t)replayData.size() && j["replay"]["hold"] == true &&
                    j["replay"]["s3"] == "pending" && j["replay"]["deleted"] == 0 && j["replay"]["deleted_why"].is_null() &&
                    j["replay"]["available"] == true && j["replay"]["keep_until"] == j["ended"].get<int64_t>() + ReplayDb::KEEP_HOLD_MS,
                    "api: 終わった試合にリプレイの様子（大きさ・確かめ待ち・S3・消す日）");
                j = get("/detections/" + std::to_string(bigSid) + "/0", st);
                Check(r, st == 200 && j["match"]["replay"]["file"] == replayFile && j["match"]["replay"]["available"] == true,
                    "api: 終わった試合の1人の検知にもリプレイの様子");
                auto noLoginReplay = cli.Get(api + "/replays/" + std::to_string(id));
                Check(r, noLoginReplay&& noLoginReplay->status == 401, "api: リプレイを落とすのもログインが要る");
                auto rep = cli.Get(api + "/replays/" + std::to_string(id), auth);
                Check(r, rep&& rep->status == 200 && rep->body == replayData &&
                    rep->get_header_value("X-Replay-Sha256") == Crypto::ToHex(replaySha) &&
                    rep->get_header_value("Content-Disposition") == "attachment; filename=\"" + replayFile + "\"",
                    "api: 管理者はリプレイをそのまま落とせて、指紋と名前が付く");
                get("/replays/0", st);
                Check(r, st == 400, "api: リプレイの番号が数でなければ 400");
                j = get("/replays/999999", st);
                Check(r, st == 404 && j["error"] == "replay_gone", "api: リプレイの無い試合は 404");
                {
                    std::ofstream out(replayDir / replayFile, std::ios::binary);
                    out << "FARP admin replay (detections stay in?)";   // 中身が DB の指紋と合わない
                }
                j = get("/replays/" + std::to_string(id), st);
                Check(r, st == 500 && j["error"] == "replay_corrupt", "api: 中身が DB と合わないリプレイは渡さない");
                std::filesystem::remove(replayDir / replayFile);
                j = get("/replays/" + std::to_string(id), st);
                Check(r, st == 404 && j["error"] == "replay_gone", "api: ファイルが無いリプレイは 404");

                svr.stop();
                th.join();
                std::error_code ec;
                std::filesystem::remove_all(replayDir, ec);
        }
        TestDb::Remove(path);
    }

    /// @brief 成績（表の版9、B2d-1）：版6の要約は成績と指紋を残し、版5までの要約は NULL のまま。指紋で送り直しを見分ける
    void TestResultDb(Result& r)
    {
        const std::string path = TestDb::NewPath("results");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            AdminMatchSummary s = MakeSummary(31, 1'800'000'000'000, true, 100, 10);
            AdminSeatResult& g = s.result[0];
            g.damage = 1234;
            g.hits = 20;
            g.headHits = 5;
            g.fired = 80;
            g.assists = 2;
            g.firstKills = 3;
            g.roundsIn = 7;
            g.roundsSurvived = 4;
            g.goneRound = GONE_NEVER;
            s.result[1].goneLead = 4;
            s.result[1].goneRound = 6;
            MatchDb::MatchRow m = MatchDb::FromSummary(7800, s, true);
            m.fingerprint = { 1, 2, 3 };
            MatchDb::MatchRow changed = m;
            changed.fingerprint = { 9 };
            const MatchDb::MatchRow old = MatchDb::FromSummary(7801, s);   // 版5までの要約（成績なし）
            w.Run([&](Db& db) {
                Transaction tx(db);
                Check(r, MatchDb::Insert(db, m) == MatchDb::Inserted::New, "result: 初めての要約は書く");
                Check(r, MatchDb::Insert(db, m) == MatchDb::Inserted::Same, "result: 同じ指紋の送り直しは、同じと分かる");
                Check(r, MatchDb::Insert(db, changed) == MatchDb::Inserted::Different, "result: 同じ試合で指紋が違えば、違うと分かる（書かない）");
                Check(r, MatchDb::Insert(db, old) == MatchDb::Inserted::New, "result: 版5までの要約（指紋なし）も書く");
                tx.Commit();
                }).get();
                Check(r, Count(w, "SELECT count(*) FROM matches WHERE fingerprint IS NOT NULL") == 1, "result: 指紋は版6の要約だけに残る");
                w.Run([&](Db& db) {
                    for (const MatchDb::MatchRow& x : MatchDb::List(db, 0, 10))
                    {
                        if (x.port == 7800)
                        {
                            const MatchDb::PlayerRow& a = x.players[0];
                            const MatchDb::PlayerRow& b = x.players[1];
                            Check(r, a.hasResult && a.damage == 1234 && a.hits == 20 && a.headHits == 5 && a.fired == 80 &&
                                a.assists == 2 && a.firstKills == 3 && a.roundsIn == 7 && a.roundsSurvived == 4 && a.goneRound == -1,
                                "result: 版6の要約の成績が読める（最後までいた人の抜けたときは -1）");
                            Check(r, b.hasResult && b.goneLead == 4 && b.goneRound == 6, "result: 抜けたときの得点と消化したラウンドが読める");
                        }
                        else
                        {
                            Check(r, !x.players[0].hasResult && x.players[0].goneRound == -1, "result: 版5までの要約は、成績が無いと読める");
                        }
                    }
                    }).get();
        }
        TestDb::Remove(path);
    }

    /// @brief 版6の要約は、DB に書き終えてから返事が来る。版5の短い要約も受ける（B2d-1）
    void TestResultLink(Result& r)
    {
        const std::string path = TestDb::NewPath("result_link");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            LiveStore live;
            MetricsRecorder rec(w);
            Collector col(live, &rec, ".");
            col.SetLineups(&w);
            uint16_t port = 0;
            for (uint16_t p = 48000; p < 48020 && port == 0; ++p)
                if (col.Start(p)) port = p;
            Check(r, port != 0, "result link: 集める係が空いているポートで待ち受けられる");
            if (port == 0) return;

            // まだつながっていない間に、要約（返事まで持つ）と通信量（溜める）を渡す。つながったら要約が先に届く
            AdminLink gs;
            gs.Configure("[Test]", ServiceKind::GameServer, 7800, 6, 3, 0, "test", port);
            AdminMatchSummary s = MakeSummary(41, NowMs(), true, 100, 10);
            s.result[0].damage = 500;
            s.result[0].goneRound = GONE_NEVER;
            s.result[1].goneRound = GONE_NEVER;
            gs.SendAcked(AdminType::MatchSummary, s.sessionId, 7800, s);
            gs.SendRecord(AdminType::MatchTraffic, MakeTraffic(41, 0));
            Check(r, WaitFor(5000.0, [&] { gs.Update(SteadyMs()); }, [&] { return gs.IsOpen() && gs.AckedCount() == 0; }),
                "result link: 版6の要約は、DB に書き終えた返事が来て手放す");

            // 版5のゲームサーバー（青緑の入れ替えで残る古い組）は、成績の分の無い要約を送る（返事は返さない）
            TcpLink::Connector v5;
            AdminHello h5{};
            h5.linkVersion = 5;
            h5.kind = ServiceKind::GameServer;
            h5.port = 7805;
            h5.instanceId = 5;
            const AdminMatchSummary s5 = MakeSummary(42, NowMs(), true, 100, 10);
            v5.SetTarget("127.0.0.1", port);
            bool sent5 = false;
            auto step = [&] {
                const double now = SteadyMs();
                if (!sent5 && v5.Update(now))
                {
                    v5.Link().SendMsg((uint8_t)AdminType::Hello, h5, now);
                    v5.Link().Send((uint8_t)AdminType::MatchSummary, &s5, ADMIN_MATCH_SUMMARY_V5, now);
                    sent5 = true;
                }
                if (sent5) v5.Link().Poll(now, [](uint8_t, const uint8_t*, size_t) {});
                };
            WaitFor(3000.0, step, [&] { return sent5; });
            WaitFor(500.0, step, [] { return false; });
            Check(r, sent5 && v5.Link().IsOpen(), "result link: 版5の、成績の分の無い要約も受ける");

            col.Stop();
            w.Run([](Db&) {}).get();
            Check(r, Count(w, "SELECT count(*) FROM matches WHERE session_id = 41 AND fingerprint IS NOT NULL") == 1 &&
                Count(w, "SELECT count(*) FROM match_players p JOIN matches m ON m.id = p.match_id WHERE m.session_id = 41 AND p.damage = 500") == 1,
                "result link: 版6の要約は、成績と指紋が DB に残る");
            Check(r, Count(w, "SELECT count(*) FROM match_traffic t JOIN matches m ON m.id = t.match_id WHERE m.session_id = 41") == 1,
                "result link: つながる前に溜めた通信量も、要約の後に書けて残る");
            Check(r, Count(w, "SELECT count(*) FROM matches WHERE session_id = 42 AND port = 7805 AND fingerprint IS NULL") == 1 &&
                Count(w, "SELECT count(*) FROM match_players p JOIN matches m ON m.id = p.match_id WHERE m.session_id = 42 AND p.damage IS NULL") == 2,
                "result link: 版5の要約は、成績と指紋が NULL のまま残る");
        }
        TestDb::Remove(path);
    }

    /// @brief リプレイの表（表の版10、R2）：置く期間と確かめ待ちの決まり、期限・上限・ディスクの空きで消す、30日で消さない試合
    void TestReplayDb(Result& r)
    {
        const int64_t t0 = 1'800'000'000'000;
        const int64_t day = ReplayDb::DAY_MS;
        const uint8_t sha[32] = { 7 };
        // 決まり（DB なし）。MakeSummary は席0が人・席1がボット
        {
            AdminMatchSummary s = MakeSummary(51, t0, true, 100, 10);
            MatchDb::MatchRow m = MatchDb::FromSummary(7800, s, true);
            ReplayDb::ReplayRow a = ReplayDb::FromSummary(m, 1000, sha);
            Check(r, a.file == Replay::FileName(51, 7800) && !a.hold && a.s3 == ReplayDb::S3_NONE && a.keepUntil == t0 + 14 * day,
                "replay db: 人のいる試合は14日、確かめ待ちにしない");
            s.seat[0].flags = SEAT_BOT;
            m = MatchDb::FromSummary(7800, s, true);
            Check(r, ReplayDb::FromSummary(m, 1000, sha).keepUntil == t0 + day, "replay db: 全員がボットの試合は1日");
            s.seat[0].flags = 0;
            s.detectRules.mode = DETECT_ENFORCE;
            s.detect[1].line = 1;
            m = MatchDb::FromSummary(7800, s, true);
            a = ReplayDb::FromSummary(m, 1000, sha);
            Check(r, a.hold && a.s3 == ReplayDb::S3_PENDING && a.keepUntil == t0 + 90 * day,
                "replay db: 検知で線を越えた人がいれば、確かめ待ちで90日・S3 へ送る印");
        }

        const std::string path = TestDb::NewPath("replays");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            // 置き場所のまね。消したら無くなる
            std::set<std::string> files;
            auto remove = [&files](const std::string& f) { return files.erase(f) > 0; };
            const int64_t mb400 = 400LL * 1024 * 1024;
            w.Run([&](Db& db) {
                Transaction tx(db);
                // 試合を4つ（1日ずつ新しい）：人・人・確かめ待ち・ファイルが無い人。どれも 400MB（合計 1.6GB で上限を超える）
                for (int k = 0; k < 4; ++k)
                {
                    AdminMatchSummary s = MakeSummary(60 + k, t0 + k * day, true, 100, 10);
                    if (k == 2)
                    {
                        s.detectRules.mode = DETECT_ENFORCE;
                        s.detect[0].line = 1;
                    }
                    const MatchDb::MatchRow m = MatchDb::FromSummary(7800, s, true);
                    MatchDb::Insert(db, m);
                    const ReplayDb::ReplayRow rp = ReplayDb::FromSummary(m, (uint32_t)mb400, sha);
                    Check(r, ReplayDb::Insert(db, rp, 60 + k, 7800), "replay db: 試合があれば書ける");
                    Check(r, !ReplayDb::Insert(db, rp, 60 + k, 7800), "replay db: 同じ試合の2回目は書かない");
                    if (k != 3) files.insert(rp.file);
                }
                Check(r, !ReplayDb::Insert(db, ReplayDb::ReplayRow{}, 999, 7800), "replay db: 試合が無ければ書かない");
                tx.Commit();
                }).get();

                ReplayDb::Swept s1, s2, s3;
                const int64_t now = t0 + 3 * day + 1;
                w.Run([&](Db& db) {
                    s1 = ReplayDb::Clean(db, now, ~0ull, remove);          // 上限：確かめ待ちでない古い物から 1GB を切るまで
                    s2 = ReplayDb::Clean(db, now, 1024ull * 1024 * 1024, remove);   // 空き 1GB（1.5GB 未満）：残りの古い物から
                    s3 = ReplayDb::Clean(db, t0 + 2 * day + 90 * day + 1, ~0ull, remove);   // 90日が過ぎたら確かめ待ちも
                    }).get();
                    Check(r, s1.capped == 2 && s1.expired == 0 && s1.disk == 0 && s1.freedBytes == 2 * mb400,
                        "replay db: 合計が上限を超えたら、確かめ待ちでない古い物から消す");
                    Check(r, s2.disk == 0 && s2.missing == 1, "replay db: 空きが足りなければ残りの古い物も消す（ファイルが無ければ「無かった」）");
                    Check(r, s3.expired == 1 && files.empty(), "replay db: 確かめ待ちも、90日が過ぎたら消す");
                    Check(r, Count(w, "SELECT count(*) FROM replays WHERE deleted_why = 2") == 2 &&
                        Count(w, "SELECT count(*) FROM replays WHERE deleted_why = 4") == 1 &&
                        Count(w, "SELECT count(*) FROM replays WHERE deleted_why = 1 AND hold = 1") == 1 &&
                        Count(w, "SELECT count(*) FROM replays WHERE deleted_at IS NULL") == 0,
                        "replay db: 消しても行は残り、消した理由が分かる");
                    w.Run([&](Db& db) {
                        ReplayDb::ReplayRow back;
                        Check(r, ReplayDb::Load(db, MatchDb::List(db, 0, 10).front().id, back) && back.deletedAt != 0 && back.sha256.size() == 32,
                            "replay db: 番号で読める");
                        }).get();

                        // 30日の片付け：ゲストの古い試合は消すが、アカウントのいる試合と、リプレイを置いている試合は残す（B-4b・R2）
                        w.Run([&](Db& db) {
                            Transaction tx(db);
                            const int64_t old = t0 - 100 * day;
                            for (int k = 0; k < 3; ++k) MatchDb::Insert(db, MatchDb::FromSummary(7800, MakeSummary(70 + k, old, true, 100, 10), true));
                            Stmt acc = db.Prepare("INSERT INTO accounts (login_id, display_name, created_at) VALUES ('keep_me', 'keep_me', 0) RETURNING id");
                            acc.Step();
                            const int64_t accountId = acc.Int64(0);
                            db.Prepare("INSERT INTO lineups (session_id, port, mode, created_at, status, created_hash) VALUES (71, 7800, 0, ?, 1, ?)")
                                .Bind(1, old).BindBlob(2, sha, sizeof(sha)).Run();
                            db.Prepare("INSERT INTO lineup_seats (session_id, port, seat, account_id, team, is_test) VALUES (71, 7800, 0, ?, 0, 0)")
                                .Bind(1, accountId).Run();
                            ReplayDb::ReplayRow live = ReplayDb::FromSummary(MatchDb::FromSummary(7800, MakeSummary(72, old, true, 100, 10), true), 10, sha);
                            live.keepUntil = t0 + 365 * day;
                            ReplayDb::Insert(db, live, 72, 7800);
                            MatchDb::Purge(db, t0 - 50 * day);
                            tx.Commit();
                            }).get();
                            Check(r, Count(w, "SELECT count(*) FROM matches WHERE session_id = 70") == 0, "replay db: ゲストだけの古い試合は30日で消す");
                            Check(r, Count(w, "SELECT count(*) FROM matches WHERE session_id = 71") == 1, "replay db: アカウントのいる試合は消さない（戦績）");
                            Check(r, Count(w, "SELECT count(*) FROM matches WHERE session_id = 72") == 1, "replay db: リプレイを置いている試合は消さない");
        }
        TestDb::Remove(path);
    }

    /// @brief 版7の要約は、リプレイの大きさと指紋を付けて届き、DB に行ができる（R2）
    void TestReplayLink(Result& r)
    {
        const std::string path = TestDb::NewPath("replay_link");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();
            LiveStore live;
            MetricsRecorder rec(w);
            Collector col(live, &rec, ".");
            col.SetLineups(&w);
            uint16_t port = 0;
            for (uint16_t p = 48040; p < 48060 && port == 0; ++p)
                if (col.Start(p)) port = p;
            Check(r, port != 0, "replay link: 集める係が空いているポートで待ち受けられる");
            if (port == 0) return;

            AdminLink gs;
            gs.Configure("[Test]", ServiceKind::GameServer, 7800, 6, 3, 0, "test", port);
            AdminMatchSummary s = MakeSummary(81, NowMs(), true, 100, 10);
            s.detectRules.mode = DETECT_ENFORCE;
            s.detect[0].line = 1;   // 検知で線を越えた（確かめ待ちになる）
            s.replayBytes = 123456;
            for (int i = 0; i < 32; ++i) s.replaySha256[i] = (uint8_t)i;
            gs.SendAcked(AdminType::MatchSummary, s.sessionId, 7800, s);
            AdminMatchSummary none = MakeSummary(82, NowMs(), true, 100, 10);   // リプレイを書かなかった試合
            gs.SendAcked(AdminType::MatchSummary, none.sessionId, 7800, none);
            Check(r, WaitFor(5000.0, [&] { gs.Update(SteadyMs()); }, [&] { return gs.IsOpen() && gs.AckedCount() == 0; }),
                "replay link: 版7の要約も、DB に書き終えた返事が来て手放す");
            col.Stop();
            w.Run([](Db&) {}).get();
            Check(r, Count(w, "SELECT count(*) FROM replays p JOIN matches m ON m.id = p.match_id WHERE m.session_id = 81 "
                "AND p.bytes = 123456 AND p.hold = 1 AND p.s3 = 1 AND length(p.sha256) = 32 AND p.file = '0000000000000051_7800.farp'") == 1,
                "replay link: リプレイの大きさ・指紋・名前・確かめ待ちの印が DB に残る");
            Check(r, Count(w, "SELECT count(*) FROM replays p JOIN matches m ON m.id = p.match_id WHERE m.session_id = 82") == 0 &&
                Count(w, "SELECT count(*) FROM matches WHERE session_id = 82") == 1,
                "replay link: リプレイの無い試合は、試合だけ書く");
        }
        TestDb::Remove(path);
    }
}

void RunMatchTests(Test::Result& r)
{
    MatchTest::TestStore(r);
    MatchTest::TestDbRoundTrip(r);
    MatchTest::TestFairness(r);
    MatchTest::TestLink(r);
    MatchTest::TestApi(r);
    MatchTest::TestDetectDb(r);
    MatchTest::TestDetectLink(r);
    MatchTest::TestTrafficDb(r);
    MatchTest::TestResultDb(r);
    MatchTest::TestResultLink(r);
    MatchTest::TestReplayDb(r);
    MatchTest::TestReplayLink(r);
}