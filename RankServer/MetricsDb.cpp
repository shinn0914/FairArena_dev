/**
 * @file MetricsDb.cpp
 * @brief サーバーの数字を DB に残す・読む。
 */
#include "MetricsDb.h"
#include "ReplayDb.h"
#include <algorithm>
#include <filesystem>
#include <cstdio>
#include <cstring>

namespace MetricsDb
{
    Range MakeRange(int64_t spanMs, int res)
    {
        Range r;
        r.spanMs = spanMs;
        r.res = res;
        const int64_t step = (int64_t)res * 1000;
        const int64_t perPoint = (spanMs + MAX_POINTS - 1) / MAX_POINTS;
        r.bucketMs = std::max<int64_t>(1, (perPoint + step - 1) / step) * step;   // res の倍数に切り上げる
        return r;
    }

    bool ParseRange(const std::string& name, Range& out)
    {
        const int64_t HOUR = 60LL * 60 * 1000;
        if (name == "6h") { out = MakeRange(6 * HOUR, 10); return true; }
        if (name == "24h") { out = MakeRange(DAY_MS, 10); return true; }
        if (name == "7d") { out = MakeRange(7 * DAY_MS, 60); return true; }
        if (name == "30d") { out = MakeRange(30 * DAY_MS, 60); return true; }
        return false;
    }

    std::vector<uint8_t> Pack(const Metrics::Values& v)
    {
        // float32 をそのまま並べる（書く所も読む所も x86-64＝リトルエンディアン。ゲームのパケットと同じ前提）
        std::vector<uint8_t> b((size_t)v.n * sizeof(float));
        if (v.n > 0) std::memcpy(b.data(), v.v.data(), b.size());
        return b;
    }

    Metrics::Values Unpack(const std::vector<uint8_t>& blob)
    {
        Metrics::Values v;
        v.n = (int)std::min<size_t>(blob.size() / sizeof(float), Metrics::MAX_FIELDS);
        if (v.n > 0) std::memcpy(v.v.data(), blob.data(), (size_t)v.n * sizeof(float));
        return v;
    }

    void LoadSeries(Db& db, Metrics::Kind kind, uint16_t port, const Range& r, int64_t now, Series& out)
    {
        out = Series{};
        out.stepMs = r.bucketMs;
        Stmt st = db.Prepare(
            "SELECT ts, n, avg_values, max_values FROM metrics "
            "WHERE kind = ? AND port = ? AND res = ? AND ts >= ? ORDER BY ts");
        st.Bind(1, (int)kind).Bind(2, (int)port).Bind(3, r.res).Bind(4, now - r.spanMs);

        // 区切りごとに、平均は n の重み付きで、最大は最大で、まとめる
        int64_t cur = -1;
        int64_t weight = 0;
        std::array<double, Metrics::MAX_FIELDS> sum{};
        Metrics::Values mx;
        auto emit = [&] {
            if (cur < 0 || weight <= 0) return;
            Metrics::Values avg;
            avg.n = mx.n;
            for (int i = 0; i < avg.n; ++i) avg.v[i] = (float)(sum[i] / (double)weight);
            out.t.push_back(cur);
            out.v.push_back(avg);
            out.mx.push_back(mx);
            };
        while (st.Step())
        {
            const int64_t ts = st.Int64(0);
            const int64_t n = st.Int64(1);
            const Metrics::Values a = Unpack(st.Blob(2));
            const Metrics::Values m = Unpack(st.Blob(3));
            const int64_t b = ts - ts % r.bucketMs;
            if (b != cur)
            {
                emit();
                cur = b;
                weight = 0;
                sum.fill(0.0);
                mx = m;
            }
            for (int i = 0; i < a.n; ++i) sum[i] += (double)a.v[i] * (double)n;
            for (int i = 0; i < m.n && i < mx.n; ++i) mx.v[i] = std::max(mx.v[i], m.v[i]);
            mx.n = std::min(mx.n, a.n);
            weight += n;
        }
        emit();
    }

    std::vector<EventRow> LoadEvents(Db& db, int64_t sinceMs, int minLevel, int limit)
    {
        std::vector<EventRow> out;
        Stmt st = db.Prepare(
            "SELECT ts, source, level, code, text FROM events WHERE ts >= ? AND level >= ? "
            "ORDER BY ts DESC, id DESC LIMIT ?");
        st.Bind(1, sinceMs).Bind(2, minLevel).Bind(3, limit);
        while (st.Step())
        {
            EventRow e;
            e.ts = st.Int64(0);
            e.source = st.Text(1);
            e.level = (int)st.Int64(2);
            e.code = st.Text(3);
            e.text = st.Text(4);
            out.push_back(std::move(e));
        }
        return out;
    }

    std::vector<uint32_t> LoadWaits(Db& db, int64_t sinceMs)
    {
        std::vector<uint32_t> out;
        Stmt st = db.Prepare("SELECT wait_ms FROM lobby_waits WHERE ts >= ?");
        st.Bind(1, sinceMs);
        while (st.Step()) out.push_back((uint32_t)st.Int64(0));
        return out;
    }

    double HostCpuAverage(Db& db, int64_t sinceMs)
    {
        Stmt st = db.Prepare("SELECT n, avg_values FROM metrics WHERE kind = 0 AND port = 0 AND res = 60 AND ts >= ?");
        st.Bind(1, sinceMs);
        double sum = 0.0;
        int64_t weight = 0;
        while (st.Step())
        {
            const int64_t n = st.Int64(0);
            const Metrics::Values a = Unpack(st.Blob(1));
            if (a.n < 1) continue;
            sum += (double)a.v[0] * (double)n;   // 0 番目が cpu_pct
            weight += n;
        }
        return weight > 0 ? sum / (double)weight : -1.0;
    }

    HostTotals LoadHostTotals(Db& db, int64_t sinceMs)
    {
        HostTotals t;
        Stmt st = db.Prepare("SELECT ts, n, avg_values FROM metrics WHERE kind = 0 AND port = 0 AND res = 60 AND ts >= ? ORDER BY ts");
        st.Bind(1, sinceMs);
        double cpuSum = 0.0;
        while (st.Step())
        {
            const int64_t n = st.Int64(1);
            const Metrics::Values a = Unpack(st.Blob(2));
            // 並びは Fields(Kind::Host)：0 が cpu_pct、6 が net_rx_kbps、7 が net_tx_kbps（どちらも KiB/s）。n は値のあった秒の数
            if (n < 1 || a.n < 8) continue;
            if (t.seconds == 0) t.firstMs = st.Int64(0);
            t.seconds += n;
            cpuSum += (double)a.v[0] * (double)n;
            t.rxBytes += (double)a.v[6] * 1024.0 * (double)n;
            t.txBytes += (double)a.v[7] * 1024.0 * (double)n;
        }
        if (t.seconds > 0) t.cpuAvgPct = cpuSum / (double)t.seconds;
        return t;
    }

    EventCounts CountEvents(Db& db, int64_t sinceMs)
    {
        EventCounts c;
        Stmt st = db.Prepare("SELECT level, count(*) FROM events WHERE ts >= ? AND level >= 1 GROUP BY level");
        st.Bind(1, sinceMs);
        while (st.Step())
        {
            if (st.Int64(0) == EventLevel::WARN) c.warn = (int)st.Int64(1);
            else c.alert += (int)st.Int64(1);
        }
        return c;
    }
}

void MetricsRecorder::Add(Metrics::Kind kind, uint16_t port, int64_t ts, const Metrics::Values& v)
{
    const std::pair<uint8_t, uint16_t> key{ (uint8_t)kind, port };
    auto& bs = buckets[key];
    for (int i = 0; i < 2; ++i)
    {
        const int64_t resMs = (int64_t)RES[i] * 1000;
        const int64_t start = ts - ts % resMs;
        Bucket& b = bs[i];
        if (b.n > 0 && b.start != start) Close(key, RES[i], b);   // 次の区切りに入った
        if (b.n == 0)
        {
            b.start = start;
            b.fields = v.n;
            b.sum.fill(0.0);
            for (int f = 0; f < v.n; ++f) b.mx[f] = v.v[f];
        }
        for (int f = 0; f < b.fields && f < v.n; ++f)
        {
            b.sum[f] += v.v[f];
            b.mx[f] = std::max(b.mx[f], v.v[f]);
        }
        ++b.n;
    }
}

void MetricsRecorder::AddWaits(uint16_t port, int64_t ts, const std::vector<uint32_t>& waitsMs)
{
    for (uint32_t w : waitsMs) waits.emplace_back(ts, port, w);
}
namespace
{
    /// @brief UTF-8 として正しくない所を U+FFFD（�）に置き換える（長すぎる書き方・サロゲート・範囲の外も正しくないと見る）
    std::string ValidUtf8(const std::string& s)
    {
        static const uint32_t MIN_OF[4] = { 0, 0x80, 0x800, 0x10000 };
        std::string out;
        out.reserve(s.size());
        size_t i = 0;
        while (i < s.size())
        {
            const unsigned char c = (unsigned char)s[i];
            if (c < 0x80) { out += (char)c; ++i; continue; }
            int n = 0;
            uint32_t cp = 0;
            if ((c & 0xE0) == 0xC0) { n = 1; cp = c & 0x1F; }
            else if ((c & 0xF0) == 0xE0) { n = 2; cp = c & 0x0F; }
            else if ((c & 0xF8) == 0xF0) { n = 3; cp = c & 0x07; }
            bool ok = n > 0 && i + (size_t)n < s.size();
            for (int k = 1; ok && k <= n; ++k)
            {
                const unsigned char d = (unsigned char)s[i + (size_t)k];
                if ((d & 0xC0) != 0x80) ok = false;
                else cp = (cp << 6) | (d & 0x3F);
            }
            if (ok && (cp < MIN_OF[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))) ok = false;
            if (ok) { out.append(s, i, (size_t)n + 1); i += (size_t)n + 1; }
            else { out += "\xEF\xBF\xBD"; ++i; }
        }
        return out;
    }
}

void MetricsRecorder::AddEvent(EventRow e)
{
    // 出来事の文はほかのサーバーから届いた物。PostgreSQL は UTF-8 として壊れた文字を入れられず、
    // 1件あるだけで、まとめて書く分（数字の履歴や試合も）が全部失敗するので、ここで置き換える
    e.source = ValidUtf8(e.source);
    e.code = ValidUtf8(e.code);
    e.text = ValidUtf8(e.text);
    events.push_back(std::move(e));
}

void MetricsRecorder::AddMatch(MatchDb::MatchRow m)
{
    matches.push_back(std::move(m));
}

void MetricsRecorder::AddConn(const MatchDb::ConnRow& c)
{
    conns.push_back(c);
}

void MetricsRecorder::AddDetection(const MatchDb::DetectRow& d)
{
    detections.push_back(d);
}

void MetricsRecorder::AddTraffic(const MatchDb::TrafficRow& t)
{
    traffic.push_back(t);
}

void MetricsRecorder::Close(const std::pair<uint8_t, uint16_t>& key, int res, Bucket& b)
{
    Row r;
    r.kind = key.first;
    r.port = key.second;
    r.res = res;
    r.ts = b.start;
    r.n = b.n;
    r.avg.n = r.mx.n = b.fields;
    for (int f = 0; f < b.fields; ++f)
    {
        r.avg.v[f] = (float)(b.sum[f] / b.n);
        r.mx.v[f] = b.mx[f];
    }
    rows.push_back(r);
    b.n = 0;
}

void MetricsRecorder::Flush(int64_t now)
{
    for (auto& [key, bs] : buckets)
    {
        for (int i = 0; i < 2; ++i)
        {
            Bucket& b = bs[i];
            // 区切りが過ぎても値が来ない（サービスが止まった）ときも、猶予の後に閉じる
            if (b.n > 0 && now >= b.start + (int64_t)RES[i] * 1000 + GRACE_MS) Close(key, RES[i], b);
        }
    }
    const bool purge = now >= nextPurgeMs;
    if (purge) nextPurgeMs = now + PURGE_INTERVAL_MS;
    if (purge || !rows.empty() || !events.empty() || !waits.empty() || !matches.empty() || !conns.empty() || !detections.empty() || !traffic.empty())
        Submit(now, purge);
}

void MetricsRecorder::FlushAll(int64_t now)
{
    for (auto& [key, bs] : buckets)
        for (int i = 0; i < 2; ++i)
            if (bs[i].n > 0) Close(key, RES[i], bs[i]);
    if (!rows.empty() || !events.empty() || !waits.empty() || !matches.empty() || !conns.empty() || !detections.empty() || !traffic.empty())
        Submit(now, false);
}

void MetricsRecorder::Submit(int64_t now, bool purge)
{
    // 今たまっている分を仕事に移して渡す（書くのは DB 係のスレッド。終わりは待たない）
    worker.Run([rows = std::move(rows), events = std::move(events), waits = std::move(waits),
        matches = std::move(matches), conns = std::move(conns), detections = std::move(detections), traffic = std::move(traffic), now, purge, dir = replayDir](Db& db) {
        try
        {
            Transaction tx(db);
            if (!rows.empty())
            {
                Stmt st = db.Prepare(
                    "INSERT INTO metrics (kind, port, res, ts, n, avg_values, max_values) VALUES (?, ?, ?, ?, ?, ?, ?) "
                    "ON CONFLICT (kind, port, res, ts) DO UPDATE SET n = excluded.n, avg_values = excluded.avg_values, "
                    "max_values = excluded.max_values");
                for (const Row& r : rows)
                {
                    const auto a = MetricsDb::Pack(r.avg);
                    const auto m = MetricsDb::Pack(r.mx);
                    st.Bind(1, (int)r.kind).Bind(2, (int)r.port).Bind(3, r.res).Bind(4, r.ts).Bind(5, r.n)
                        .BindBlob(6, a.data(), a.size()).BindBlob(7, m.data(), m.size());
                    st.Run();
                    st.Reset();
                }
            }
            if (!events.empty())
            {
                Stmt st = db.Prepare("INSERT INTO events (ts, source, level, code, text) VALUES (?, ?, ?, ?, ?)");
                for (const EventRow& e : events)
                {
                    st.Bind(1, e.ts).Bind(2, e.source).Bind(3, e.level).Bind(4, e.code).Bind(5, e.text);
                    st.Run();
                    st.Reset();
                }
            }
            if (!waits.empty())
            {
                Stmt st = db.Prepare("INSERT INTO lobby_waits (ts, port, wait_ms) VALUES (?, ?, ?)");
                for (const auto& [ts, port, w] : waits)
                {
                    st.Bind(1, ts).Bind(2, (int)port).Bind(3, (int64_t)w);
                    st.Run();
                    st.Reset();
                }
            }
            for (const MatchDb::MatchRow& m : matches) MatchDb::Insert(db, m);
            for (const MatchDb::ConnRow& c : conns) MatchDb::InsertConn(db, c);
            for (const MatchDb::DetectRow& d : detections) MatchDb::InsertDetection(db, d);
            for (const MatchDb::TrafficRow& t : traffic) MatchDb::InsertTraffic(db, t);   // 試合（matches）の後に書く（A1）
            if (purge)
            {
                db.Prepare("DELETE FROM metrics WHERE res = 10 AND ts < ?").Bind(1, now - MetricsDb::KEEP_10S_MS).Run();
                db.Prepare("DELETE FROM metrics WHERE res = 60 AND ts < ?").Bind(1, now - MetricsDb::KEEP_60S_MS).Run();
                db.Prepare("DELETE FROM events WHERE ts < ?").Bind(1, now - MetricsDb::KEEP_60S_MS).Run();
                db.Prepare("DELETE FROM lobby_waits WHERE ts < ?").Bind(1, now - MetricsDb::KEEP_60S_MS).Run();
                MatchDb::Purge(db, now - MetricsDb::KEEP_60S_MS);   // 試合・つながりの出来事・検知も30日（M3・M4b）
                // リプレイ（R2）：期限・合計の上限・ディスクの空きで消す（R-2a・RS-3b）
                if (!dir.empty())
                {
                    std::error_code ec;
                    const std::filesystem::space_info sp = std::filesystem::space(dir, ec);
                    const ReplayDb::Swept sw = ReplayDb::Clean(db, now, ec ? ~0ull : (uint64_t)sp.available, [&dir](const std::string& f) {
                        std::error_code e;
                        return std::filesystem::remove(std::filesystem::path(dir) / f, e);
                        });
                    if (sw.expired + sw.capped + sw.disk + sw.missing > 0)
                        std::printf("[Rank] リプレイを消しました：期限 %d・上限 %d・ディスクの空き %d・ファイルが無かった %d（%lld MB）\n",
                            sw.expired, sw.capped, sw.disk, sw.missing, (long long)(sw.freedBytes / (1024 * 1024)));
                }
            }
            tx.Commit();
        }
        catch (const DbError& e)
        {
            std::printf("[Rank] サーバーの数字を DB に書けませんでした: %s\n", e.what());
        }
        });
    rows.clear();
    events.clear();
    waits.clear();
    matches.clear();
    conns.clear();
    detections.clear();
    traffic.clear();
}