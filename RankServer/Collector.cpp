/**
 * @file Collector.cpp
 * @brief 集める係（7791 と機械の数字）。
 */
#include "Link/TcpLink.h"   // winsock2.h を先に読む
#include "Collector.h"
#include "HostStats.h"
#include "LineupDb.h"
#include "NginxStats.h"
#include "ReplayDb.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <future>
#include <memory>
#include <utility>
#include <vector>

namespace
{
    int64_t UnixMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    }

    double SteadyMs()
    {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    }

    /// @brief DB に書いている途中の知らせ（版5、B2c）。書き終えたら、この返事を返す
    struct PendingAck
    {
        std::future<void> done;
        AdminAck ack{};
    };

    /// @brief 1本の接続と、名乗った中身
    struct Peer
    {
        std::deque<PendingAck> acks;   ///< DB に書いている途中の知らせ（渡した順に書き終わる）
        std::unique_ptr<TcpLink::Conn> conn = std::make_unique<TcpLink::Conn>();
        bool named = false;
        bool bye = false;
        ServiceKind kind = ServiceKind::GameServer;
        uint16_t port = 0;
        uint64_t instanceId = 0;
        uint16_t linkVersion = 0;     ///< 名乗った版（版2のサーバーは、試合の様子と要約の後ろの検知の分を送らない）
        double openedMs = 0.0;
        double eventWindowMs = 0.0;   ///< 出来事を数えている1秒の始まり
        int eventCount = 0;           ///< この1秒に受けた出来事
        int eventDropped = 0;         ///< この1秒に、多すぎて捨てた出来事
    };

    /// @brief 出来事の種類の名前として正しいか（英小文字・数字・_、1〜23 文字）
    bool ValidCode(const char* code, size_t cap)
    {
        const size_t n = strnlen(code, cap);
        if (n == 0 || n >= cap) return false;
        for (size_t i = 0; i < n; ++i)
        {
            const char ch = code[i];
            if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
        }
        return true;
    }

    std::string Name(ServiceKind kind, uint16_t port)
    {
        return std::string(Metrics::KindName((Metrics::Kind)kind)) + ":" + std::to_string(port);
    }

    /// @brief 試合のメッセージ（版2）を受けてよいか。名乗ったゲームサーバーから、大きさがぴったりのときだけ。違えば切る。
    ///        wantV2 は版2のサーバーが送る大きさ（版3で後ろに足した検知の分が無い。0 は版3で形を変えていないもの）
    bool MatchMessageOk(Peer& p, size_t size, size_t want, const char* what, size_t wantV2 = 0)
    {
        const bool sizeOk = size == want || (wantV2 != 0 && p.linkVersion < 3 && size == wantV2);
        if (p.named && p.kind == ServiceKind::GameServer && sizeOk) return true;
        std::printf("[Rank] 管理の連絡口：%s が形の違う%sを送ってきたので切りました（%u バイト）\n",
            p.named ? Name(p.kind, p.port).c_str() : "名乗っていない接続", what, (unsigned)size);
        p.conn->Close();
        return false;
    }

    /// @brief 中身がありえない試合のメッセージ（人数・モードが範囲の外など）。切る
    void BadMatch(Peer& p, const char* what)
    {
        std::printf("[Rank] 管理の連絡口：%s がありえない%sを送ってきたので切りました\n", Name(p.kind, p.port).c_str(), what);
        p.conn->Close();
    }
}

struct Collector::Impl
{
    TcpLink::Listener listener;
    std::vector<Peer> peers;
    bool wsa = false;
};

Collector::Collector(LiveStore& store, MetricsRecorder* recorder, std::string diskPath)
    : store(store), recorder(recorder), diskPath(std::move(diskPath)), impl(std::make_unique<Impl>()) {}

Collector::~Collector()
{
    Stop();
#ifdef _WIN32
    if (impl->wsa) WSACleanup();
#endif
}

bool Collector::Start(uint16_t port)
{
    if (th.joinable()) return false;
#ifdef _WIN32
    if (!impl->wsa)
    {
        WSADATA w;
        if (WSAStartup(MAKEWORD(2, 2), &w) != 0) return false;
        impl->wsa = true;
    }
#endif
    if (!impl->listener.Open(port)) return false;
    stopFlag = false;
    th = std::thread([this] { Run(); });
    return true;
}

void Collector::Stop()
{
    stopFlag = true;
    const bool wasRunning = th.joinable();
    if (wasRunning) th.join();
    impl->listener.Close();
    impl->peers.clear();
    // スレッドが止まった後なので、ここで DB に残す係を使ってよい
    if (wasRunning && recorder)
    {
        for (EventRow& e : store.TakeEvents()) recorder->AddEvent(std::move(e));
        recorder->FlushAll(UnixMs());
    }
}

void Collector::Run()
{
    HostStats hostStats(diskPath);
    NginxStats nginxStats(nginxUrl);
    double nextHostMs = 0.0;
    std::vector<Peer>& peers = impl->peers;

    while (!stopFlag)
    {
        const double steady = SteadyMs();
        const int64_t now = UnixMs();

        // 新しい接続
        for (TcpLink::Socket s; (s = impl->listener.Accept()) != TcpLink::BAD_SOCKET; )
        {
            if (peers.size() >= MAX_CONNS) { TcpLink::CloseSocket(s); continue; }
            Peer p;
            p.conn->Attach(s, steady);
            p.openedMs = steady;
            peers.push_back(std::move(p));
        }

        // 届いた物を読む
        for (Peer& p : peers)
        {
            p.conn->Poll(steady, [&](uint8_t type, const uint8_t* body, size_t size) {
                switch ((AdminType)type)
                {
                case AdminType::Hello:
                {
                    AdminHello h{};
                    if (p.named || size != sizeof(AdminHello)) { p.conn->Close(); return; }
                    std::memcpy(&h, body, sizeof(h));
                    if (h.linkVersion < ADMIN_LINK_MIN_VERSION || h.linkVersion > ADMIN_LINK_VERSION || AdminMetricsSize(h.kind) == 0)
                    {
                        char text[160];
                        std::snprintf(text, sizeof(text), "版か種類の違う名乗りを断りました（版 %u・種類 %u・ポート %u）",
                            (unsigned)h.linkVersion, (unsigned)h.kind, (unsigned)h.port);
                        std::printf("[Rank] 管理の連絡口：%s\n", text);
                        if (recorder) recorder->AddEvent({ now, "rank", EventLevel::WARN, "link_rejected", text });
                        p.conn->Close();
                        return;
                    }
                    p.named = true;
                    p.kind = h.kind;
                    p.port = h.port;
                    p.instanceId = h.instanceId;
                    p.linkVersion = h.linkVersion;
                    store.OnHello(h, now);
                    std::printf("[Rank] 管理の連絡口：%s がつながりました\n", Name(p.kind, p.port).c_str());
                    break;
                }
                case AdminType::Metrics:
                    if (!p.named)
                    {
                        std::printf("[Rank] 管理の連絡口：名乗る前に数字を送ってきたので切りました\n");
                        p.conn->Close();
                    }
                    else
                    {
                        Metrics::Values stored;
                        std::vector<uint32_t> waits;
                        if (!store.OnMetrics(p.kind, p.port, p.instanceId, body, size, now, &stored, &waits))
                        {
                            std::printf("[Rank] 管理の連絡口：%s が大きさの違う数字を送ってきたので切りました（%u バイト）\n",
                                Name(p.kind, p.port).c_str(), (unsigned)size);
                            p.conn->Close();
                        }
                        else if (recorder && stored.n > 0)
                        {
                            recorder->Add((Metrics::Kind)p.kind, p.port, now, stored);
                            if (!waits.empty()) recorder->AddWaits(p.port, now, waits);
                        }
                    }
                    break;
                case AdminType::Event:
                {
                    AdminEventHead head{};
                    if (!p.named || size < sizeof(head) || size - sizeof(head) > ADMIN_EVENT_MAX_TEXT) { p.conn->Close(); return; }
                    std::memcpy(&head, body, sizeof(head));
                    if (head.level > EventLevel::ALERT || !ValidCode(head.code, sizeof(head.code))) { p.conn->Close(); return; }
                    // 1つのサーバーから1秒に MAX_EVENTS_PER_SEC 件まで（多すぎる分は数えて捨てる）
                    if (steady - p.eventWindowMs >= 1000.0) { p.eventWindowMs = steady; p.eventCount = 0; }
                    if (++p.eventCount > MAX_EVENTS_PER_SEC) { ++p.eventDropped; break; }
                    if (recorder)
                    {
                        recorder->AddEvent({ head.ts, Name(p.kind, p.port), head.level,
                            std::string(head.code, strnlen(head.code, sizeof(head.code))),
                            std::string((const char*)body + sizeof(head), size - sizeof(head)) });
                    }
                    break;
                }
                case AdminType::MatchLive:
                {
                    // 試合のメッセージは、名乗ったゲームサーバーだけ。形がおかしければ切る（版2、M3）
                    AdminMatchLive m{};
                    if (!MatchMessageOk(p, size, sizeof(m), "試合の様子", ADMIN_MATCH_LIVE_V2)) return;
                    std::memcpy(&m, body, size);   // 版2なら、後ろの検知の分は 0 のまま
                    if (m.seats == 0 || m.seats > ADMIN_SEATS || m.mode > 2 || m.detectRules.mode > DETECT_ENFORCE) { BadMatch(p, "試合の様子"); return; }
                    if (matches) matches->OnLive(p.port, m, now);
                    break;
                }
                case AdminType::MatchSummary:
                {
                    // 大きさは名乗った版で決まる（版2は検知の分が無く、版3〜5は成績の分が、版6はリプレイの分が無い）
                    AdminMatchSummary s{};
                    const size_t want = p.linkVersion < 3 ? ADMIN_MATCH_SUMMARY_V2 : p.linkVersion < 6 ? ADMIN_MATCH_SUMMARY_V5 :
                        p.linkVersion < 7 ? ADMIN_MATCH_SUMMARY_V6 : sizeof(s);
                    if (!MatchMessageOk(p, size, want, "試合の要約")) return;
                    std::memcpy(&s, body, size);  // 古い版なら、後ろの検知・成績・リプレイの分は 0 のまま
                    if (s.seats == 0 || s.seats > ADMIN_SEATS || s.mode > 2 || s.pairCount > ADMIN_PAIRS || s.detectRules.mode > DETECT_ENFORCE)
                    {
                        BadMatch(p, "試合の要約");
                        return;
                    }
                    if (matches) matches->OnSummary(s.sessionId);   // 終わったので、今の試合の一覧から外す
                    // 版6（B2d-1）は、DB に書き終えてから返事を返す（ゲームサーバーは返事が来るまで送り直す）。
                    // 同じ DB 係に順に渡すので、この後に届く通信量より先に書く。版5までは今までどおり溜めて書く
                    MatchDb::MatchRow row = MatchDb::FromSummary(p.port, s, p.linkVersion >= 6);
                    // 版7（R2）はリプレイの大きさと指紋も付く。置く期間と確かめ待ちの印は、ここで要約から決める
                    const bool hasReplay = p.linkVersion >= 7 && s.replayBytes > 0;
                    const ReplayDb::ReplayRow replay = hasReplay ? ReplayDb::FromSummary(row, s.replayBytes, s.replaySha256) : ReplayDb::ReplayRow{};
                    if (p.linkVersion >= 6 && lineupWorker)
                    {
                        row.fingerprint = Crypto::Sha256(std::string((const char*)body, size));
                        PendingAck pa;
                        pa.ack.type = type;
                        pa.ack.sessionId = s.sessionId;
                        pa.ack.port = p.port;
                        pa.done = lineupWorker->Run([row, replay, hasReplay](Db& db) {
                            Transaction tx(db);
                            const MatchDb::Inserted ins = MatchDb::Insert(db, row);
                            if (ins == MatchDb::Inserted::Different)
                                std::printf("[Rank] 試合の要約：同じ試合（%llu・%d）で中身の違う要約が来たので、書きませんでした\n",
                                    (unsigned long long)row.sessionId, row.port);
                            else if (ins == MatchDb::Inserted::New && hasReplay)
                                ReplayDb::Insert(db, replay, row.sessionId, row.port);   // 同じトランザクションで（R2）
                            tx.Commit();
                            });
                        p.acks.push_back(std::move(pa));
                    }
                    else if (recorder) recorder->AddMatch(std::move(row));
                    break;
                }
                case AdminType::ConnEvent:
                {
                    AdminConnEvent e{};
                    if (!MatchMessageOk(p, size, sizeof(e), "つながりの出来事")) return;
                    std::memcpy(&e, body, sizeof(e));
                    if (e.kind < CONN_DROP || e.kind > CONN_MIGRATE || e.seat >= ADMIN_SEATS) { BadMatch(p, "つながりの出来事"); return; }
                    // 出来事と同じ数え方で、1つのサーバーから1秒に MAX_EVENTS_PER_SEC 件まで
                    if (steady - p.eventWindowMs >= 1000.0) { p.eventWindowMs = steady; p.eventCount = 0; }
                    if (++p.eventCount > MAX_EVENTS_PER_SEC) { ++p.eventDropped; break; }
                    if (recorder) recorder->AddConn(MatchDb::FromConn(p.port, e));
                    break;
                }
                case AdminType::Detection:
                {
                    // 検知（版3、M4b）。名乗ったゲームサーバーから、大きさがぴったりで、種類と席がありえる値のときだけ
                    AdminDetection d{};
                    if (!MatchMessageOk(p, size, sizeof(d), "検知")) return;
                    std::memcpy(&d, body, sizeof(d));
                    if (d.seat >= ADMIN_SEATS || d.kind >= ADMIN_DETECT_KINDS || d.stage < 1 || d.stage > 3) { BadMatch(p, "検知"); return; }
                    // 出来事と同じ数え方で、1つのサーバーから1秒に MAX_EVENTS_PER_SEC 件まで
                    if (steady - p.eventWindowMs >= 1000.0) { p.eventWindowMs = steady; p.eventCount = 0; }
                    if (++p.eventCount > MAX_EVENTS_PER_SEC) { ++p.eventDropped; break; }
                    if (recorder) recorder->AddDetection(MatchDb::FromDetection(p.port, d));
                    break;
                }
                case AdminType::MatchTraffic:
                {
                    // 1人分の通信量（版4、A1）。名乗ったゲームサーバーから、大きさがぴったりで、席がありえる値のときだけ
                    AdminSeatTraffic t{};
                    if (!MatchMessageOk(p, size, sizeof(t), "通信量")) return;
                    std::memcpy(&t, body, sizeof(t));
                    if (t.seat >= ADMIN_SEATS) { BadMatch(p, "通信量"); return; }
                    if (recorder) recorder->AddTraffic(MatchDb::FromTraffic(p.port, t));
                    break;
                }
                case AdminType::MatchCreated:
                case AdminType::MatchClosed:
                {
                    // 組んだ知らせ・終わりの知らせは、名乗ったマッチメイカー（版5）からだけ。形がおかしければ切る（B2c）
                    const bool created = (AdminType)type == AdminType::MatchCreated;
                    const char* what = created ? "組んだ知らせ" : "終わりの知らせ";
                    const size_t want = created ? sizeof(AdminMatchCreated) : sizeof(AdminMatchClosed);
                    if (!p.named || p.kind != ServiceKind::MatchMaker || p.linkVersion < 5 || size != want || !lineupWorker)
                    {
                        std::printf("[Rank] 管理の連絡口：%s が受けられない%sを送ってきたので切りました（%u バイト）\n",
                            p.named ? Name(p.kind, p.port).c_str() : "名乗っていない接続", what, (unsigned)size);
                        p.conn->Close();
                        return;
                    }
                    PendingAck pa;
                    pa.ack.type = type;
                    if (created)
                    {
                        AdminMatchCreated m{};
                        std::memcpy(&m, body, sizeof(m));
                        if (m.seats == 0 || m.seats > ADMIN_SEATS || m.mode > 2) { BadMatch(p, what); return; }
                        pa.ack.sessionId = m.sessionId;
                        pa.ack.port = m.port;
                        pa.done = lineupWorker->Run([m, now](Db& db) {
                            if (LineupDb::Record(db, m, now) == LineupDb::Recorded::Different)
                                std::printf("[Rank] 組んだ知らせ：同じ試合（%llu・%u）で中身の違う知らせが来たので、書きませんでした\n",
                                    (unsigned long long)m.sessionId, (unsigned)m.port);
                            });
                    }
                    else
                    {
                        AdminMatchClosed m{};
                        std::memcpy(&m, body, sizeof(m));
                        pa.ack.sessionId = m.sessionId;
                        pa.ack.port = m.port;
                        pa.done = lineupWorker->Run([m](Db& db) { LineupDb::Close(db, m); });
                    }
                    p.acks.push_back(std::move(pa));
                    break;
                }
                case AdminType::Bye:
                    if (p.named)
                    {
                        store.OnBye(p.kind, p.port, p.instanceId, now);
                        p.bye = true;
                        std::printf("[Rank] 管理の連絡口：%s が停止の合図で止まりました\n", Name(p.kind, p.port).c_str());
                    }
                    p.conn->Close();
                    break;
                default:
                    p.conn->Close();
                    break;
                }
                });

                // 書き終えた知らせに返事を返す（版5、B2c・版6、B2d-1）。書けなかった（DB の不具合）ときは返さず、送り直しを待つ
                while (!p.acks.empty() && p.acks.front().done.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                {
                    PendingAck pa = std::move(p.acks.front());
                    p.acks.pop_front();
                    try
                    {
                        pa.done.get();
                        if (p.conn->IsOpen()) p.conn->SendMsg((uint8_t)AdminType::Ack, pa.ack, steady);
                    }
                    catch (const DbError& e)
                    {
                        std::printf("[Rank] 管理の連絡口：%s の知らせを DB に書けません（返事を返さず、送り直しを待ちます）: %s\n", Name(p.kind, p.port).c_str(), e.what());
                    }
                }

            if (!p.named && p.conn->IsOpen() && steady - p.openedMs > HELLO_TIMEOUT_MS) p.conn->Close();   // 名乗らない

            // 多すぎて捨てた出来事は、1秒の区切りでまとめて1件の出来事にする
            if (p.eventDropped > 0 && steady - p.eventWindowMs >= 1000.0)
            {
                const std::string text = std::to_string(p.eventDropped) + " 件の出来事を、多すぎるので捨てました（1秒に " +
                    std::to_string(MAX_EVENTS_PER_SEC) + " 件まで）";
                std::printf("[Rank] 管理の連絡口：%s が %s\n", Name(p.kind, p.port).c_str(), text.c_str());
                if (recorder) recorder->AddEvent({ now, Name(p.kind, p.port), EventLevel::WARN, "events_dropped", text });
                p.eventDropped = 0;
            }
        }

        // 切れた接続を片付ける
        for (auto it = peers.begin(); it != peers.end(); )
        {
            if (it->conn->IsOpen()) { ++it; continue; }
            if (it->named && !it->bye)
            {
                store.OnDisconnect(it->kind, it->port, it->instanceId, now);
                std::printf("[Rank] 管理の連絡口：%s が切れました\n", Name(it->kind, it->port).c_str());
            }
            it = peers.erase(it);
        }
        std::fflush(stdout);

        // 1秒ごとに機械の数字
        if (steady >= nextHostMs)
        {
            Metrics::Values v;
            std::vector<float> cores;
            hostStats.Sample(v, cores);
            store.OnHost(v, cores, now);
            if (recorder) recorder->Add(Metrics::Kind::Host, 0, now, v);
            // nginx（EC2 だけ）。読めなかった秒は何も入れない（画面には最後に読めた時刻が出る）
            Metrics::Values nv;
            if (nginxStats.Valid() && nginxStats.Sample(nv))
            {
                store.OnNginx(nv, now);
                if (recorder) recorder->Add(Metrics::Kind::Nginx, 0, now, nv);
            }
            nextHostMs = (nextHostMs == 0.0 || steady - nextHostMs > 1000.0) ? steady + 1000.0 : nextHostMs + 1000.0;
        }

        // 止まった・起動し直した、の出来事と、区切りの過ぎた値を DB に残す
        store.Tick(now);
        if (matches) matches->Tick(now);   // 様子が届かなくなった試合を外す（M3）
        std::vector<EventRow> evs = store.TakeEvents();
        if (recorder)
        {
            for (EventRow& e : evs) recorder->AddEvent(std::move(e));
            recorder->Flush(now);
        }

        // 何か届くか、次に機械を読む時刻か、止める合図を見る時刻（200ms）まで眠る
        std::vector<TcpLink::Socket> socks;
        socks.push_back(impl->listener.Handle());
        for (const Peer& p : peers) socks.push_back(p.conn->Handle());
        int waitMs = (int)(nextHostMs - SteadyMs());
        if (waitMs > 200) waitMs = 200;
        if (waitMs < 1) waitMs = 1;
        TcpLink::WaitReadable(socks, waitMs);
    }
}