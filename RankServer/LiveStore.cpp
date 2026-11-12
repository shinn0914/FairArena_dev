/**
 * @file LiveStore.cpp
 * @brief 今の数字と、直近1時間の毎秒の値。
 */
#include "LiveStore.h"
#include <cstring>

namespace Metrics
{
    const char* KindName(Kind k)
    {
        switch (k)
        {
        case Kind::Host:       return "host";
        case Kind::GameServer: return "gameserver";
        case Kind::Lobby:      return "lobby";
        case Kind::MatchMaker: return "matchmaker";
        case Kind::Relay:      return "relay";
        case Kind::Nginx:      return "nginx";
        }
        return "";
    }

    bool KindFromName(const std::string& name, Kind& out)
    {
        for (int i = 0; i <= (int)Kind::Nginx; ++i)
        {
            if (name == KindName((Kind)i)) { out = (Kind)i; return true; }
        }
        return false;
    }

    const std::vector<std::string>& Fields(Kind k)
    {
        // 並びを変えると、API の読み手（画面・専用の道具）と、あとの DB の列も変わる。足すときは後ろへ
        static const std::vector<std::string> host = {
            "cpu_pct", "steal_pct", "mem_used_mb", "mem_total_mb", "disk_free_mb", "disk_total_mb",
            "net_rx_kbps", "net_tx_kbps" };
        static const std::vector<std::string> game = {
            "cpu_pct", "rss_mb", "loop_hz", "work_avg_ms", "work_max_ms", "over_budget",
            "sessions", "pending", "players", "accepting", "in_kbps", "out_kbps", "in_pps", "out_pps",
            "starve", "hold" };
        static const std::vector<std::string> lobby = {
            "cpu_pct", "rss_mb", "loop_hz", "clients", "mm_connected", "queued_duel", "queued_team", "queued_ffa",
            "matched", "rej_version", "rej_mode", "rej_no_server", "rej_maintenance" };
        static const std::vector<std::string> match = {
            "cpu_pct", "rss_mb", "loop_hz", "lobbies", "servers", "tickets", "waiting", "placing",
            "matches", "failed", "maintenance" };
        static const std::vector<std::string> relay = {
            "cpu_pct", "rss_mb", "sessions", "max_sessions", "msgs_up", "msgs_down", "kb_up", "kb_down",
            "dropped", "rejected", "stun" };
        static const std::vector<std::string> nginx = {
            "active", "reading", "writing", "waiting", "accepts_ps", "requests_ps" };
        static const std::vector<std::string> none;
        switch (k)
        {
        case Kind::Host:       return host;
        case Kind::GameServer: return game;
        case Kind::Lobby:      return lobby;
        case Kind::MatchMaker: return match;
        case Kind::Relay:      return relay;
        case Kind::Nginx:      return nginx;
        }
        return none;
    }
}

namespace
{
    using Metrics::Values;

    /// @brief 値を1つ足す
    void Push(Values& out, double x)
    {
        if (out.n < Metrics::MAX_FIELDS) out.v[out.n++] = (float)x;
    }

    constexpr double MB = 1024.0 * 1024.0;

    /**
     * @brief Metrics の中身を、決まった並びの値にする（最初の cpu_pct は呼んだ側が後で入れる）。
     *        大きさが違えば false
     */
    bool Decode(ServiceKind kind, const uint8_t* body, size_t size, Values& out, AdminProc& proc,
        std::vector<uint32_t>& waitsOut)
    {
        if (size != AdminMetricsSize(kind)) return false;
        out = Values{};
        Push(out, 0.0);   // cpu_pct
        switch (kind)
        {
        case ServiceKind::GameServer:
        {
            AdminGameMetrics m; std::memcpy(&m, body, sizeof(m));
            proc = m.proc;
            Push(out, m.proc.rssBytes / MB);
            Push(out, m.loopHz); Push(out, m.workAvgMs); Push(out, m.workMaxMs); Push(out, m.overBudget);
            Push(out, m.sessions); Push(out, m.pending); Push(out, m.players); Push(out, m.accepting);
            Push(out, m.inKBps); Push(out, m.outKBps); Push(out, m.inPktps); Push(out, m.outPktps);
            Push(out, m.starve); Push(out, m.hold);
            return true;
        }
        case ServiceKind::Lobby:
        {
            AdminLobbyMetrics m; std::memcpy(&m, body, sizeof(m));
            proc = m.proc;
            Push(out, m.proc.rssBytes / MB);
            Push(out, m.loopHz); Push(out, m.clients); Push(out, m.mmConnected);
            for (int i = 0; i < AdminLobbyMetrics::MODES; ++i) Push(out, m.queued[i]);
            Push(out, m.matched);
            for (int i = 0; i < AdminLobbyMetrics::REASONS; ++i) Push(out, m.rejected[i]);
            const int n = m.waitCount < AdminLobbyMetrics::MAX_WAITS ? m.waitCount : AdminLobbyMetrics::MAX_WAITS;
            for (int i = 0; i < n; ++i) waitsOut.push_back(m.waitMs[i]);
            return true;
        }
        case ServiceKind::MatchMaker:
        {
            AdminMatchMetrics m; std::memcpy(&m, body, sizeof(m));
            proc = m.proc;
            Push(out, m.proc.rssBytes / MB);
            Push(out, m.loopHz); Push(out, m.lobbies); Push(out, m.servers); Push(out, m.tickets);
            Push(out, m.waiting); Push(out, m.placing); Push(out, m.matches); Push(out, m.failed);
            Push(out, m.maintenance);
            return true;
        }
        case ServiceKind::Relay:
        {
            AdminRelayMetrics m; std::memcpy(&m, body, sizeof(m));
            proc = m.proc;
            Push(out, m.proc.rssBytes / MB);
            Push(out, m.sessions); Push(out, m.maxSessions); Push(out, m.msgsUp); Push(out, m.msgsDown);
            Push(out, m.bytesUp / 1024.0); Push(out, m.bytesDown / 1024.0);
            Push(out, m.dropped); Push(out, m.rejected); Push(out, m.stunBindings);
            return true;
        }
        }
        return false;
    }
}

void LiveStore::Trim(std::deque<Point>& points, int64_t now)
{
    while (!points.empty() && points.front().t < now - KEEP_MS) points.pop_front();
}

void LiveStore::AddEvent(int64_t ts, const Key& key, int level, const char* code, const std::string& text)
{
    EventRow e;
    e.ts = ts;
    e.source = std::string(Metrics::KindName((Metrics::Kind)key.first)) + ":" + std::to_string(key.second);
    e.level = level;
    e.code = code;
    e.text = text;
    events.push_back(std::move(e));
}

void LiveStore::OnHello(const AdminHello& h, int64_t now)
{
    std::lock_guard<std::mutex> lock(mtx);
    const Key key{ (uint8_t)h.kind, h.port };
    Service& s = services[key];
    const bool known = s.hello.instanceId != 0 || s.lastSeenMs != 0;
    if (!known)
    {
        AddEvent(now, key, EventLevel::INFO, "service_up", "つながりました");
    }
    else if (s.hello.instanceId != h.instanceId)
    {
        ++s.restarts;   // 別のプロセスになった
        AddEvent(now, key, EventLevel::WARN, "service_restart", "起動し直しました（" + std::to_string(s.restarts) + " 回目）");
    }
    else if (s.downReported)
    {
        AddEvent(now, key, EventLevel::INFO, "service_back", "つながり直しました");
    }
    if (!known || s.hello.instanceId != h.instanceId || !s.connected) s.upSinceMs = now;
    s.hello = h;
    s.connected = true;
    s.bye = false;
    s.downReported = false;
    s.lastSeenMs = now;
    s.hasCpu = false;   // 別のプロセスの CPU 時間とは差を取らない
}

bool LiveStore::OnMetrics(ServiceKind kind, uint16_t port, uint64_t instanceId, const uint8_t* body, size_t size, int64_t now,
    Values* stored, std::vector<uint32_t>* waitsOut)
{
    Values v;
    AdminProc proc{};
    std::vector<uint32_t> newWaits;
    if (stored) *stored = Values{};
    if (!Decode(kind, body, size, v, proc, newWaits)) return false;

    std::lock_guard<std::mutex> lock(mtx);
    const Key key{ (uint8_t)kind, port };
    auto it = services.find(key);
    if (it == services.end() || it->second.hello.instanceId != instanceId) return true;   // 古い接続の残り。捨てる
    Service& s = it->second;

    // CPU の使用率：前の値からの CPU 時間の差 ÷ 経った時間（1コアを使い切ると 100%）
    if (s.hasCpu && proc.cpuUs >= s.prevCpuUs && now > s.prevCpuMs)
        v.v[0] = (float)((proc.cpuUs - s.prevCpuUs) / 10.0 / (double)(now - s.prevCpuMs));
    else if (s.hasValues)
        v.v[0] = s.last.v[0];   // 最初の1回と、時刻が戻ったときは前の値のまま
    s.hasCpu = true;
    s.prevCpuUs = proc.cpuUs;
    s.prevCpuMs = now;

    if (s.downReported)
    {
        AddEvent(now, key, EventLevel::INFO, "service_back", "数字が届くようになりました");
        s.downReported = false;
    }
    s.last = v;
    s.hasValues = true;
    s.lastMs = now;
    s.lastSeenMs = now;
    s.points.push_back({ now, v });
    Trim(s.points, now);

    for (uint32_t w : newWaits) waits.push_back({ now, w });
    while (!waits.empty() && waits.front().first < now - KEEP_MS) waits.pop_front();
    if (stored) *stored = v;
    if (waitsOut) *waitsOut = newWaits;
    return true;
}

void LiveStore::OnBye(ServiceKind kind, uint16_t port, uint64_t instanceId, int64_t now)
{
    std::lock_guard<std::mutex> lock(mtx);
    const Key key{ (uint8_t)kind, port };
    auto it = services.find(key);
    if (it == services.end() || it->second.hello.instanceId != instanceId) return;
    it->second.bye = true;
    it->second.byeMs = now;
    it->second.connected = false;
    AddEvent(now, key, EventLevel::INFO, "service_stopped", "停止の合図で止まりました");
}

void LiveStore::OnDisconnect(ServiceKind kind, uint16_t port, uint64_t instanceId, int64_t now)
{
    std::lock_guard<std::mutex> lock(mtx);
    const Key key{ (uint8_t)kind, port };
    auto it = services.find(key);
    if (it == services.end() || it->second.hello.instanceId != instanceId) return;   // もう次のプロセスが名乗っている
    Service& s = it->second;
    if (s.connected && !s.bye && !s.downReported)
    {
        AddEvent(now, key, EventLevel::ALERT, "service_down", "停止の合図なしに接続が切れました（落ちたかもしれません）");
        s.downReported = true;
    }
    s.connected = false;
}

void LiveStore::Tick(int64_t now)
{
    std::lock_guard<std::mutex> lock(mtx);
    for (auto& [key, s] : services)
    {
        if (!s.connected || s.bye || s.downReported || now - s.lastSeenMs < DOWN_MS) continue;
        AddEvent(now, key, EventLevel::ALERT, "service_down", "つながったまま 3 秒以上数字が届きません（固まっているかもしれません）");
        s.downReported = true;
    }
}

std::vector<EventRow> LiveStore::TakeEvents()
{
    std::lock_guard<std::mutex> lock(mtx);
    std::vector<EventRow> out;
    out.swap(events);
    return out;
}

void LiveStore::OnHost(const Values& v, const std::vector<float>& cores, int64_t now)
{
    std::lock_guard<std::mutex> lock(mtx);
    host.hasValues = true;
    host.lastMs = now;
    host.last = v;
    host.cores = cores;
    hostPoints.push_back({ now, v });
    Trim(hostPoints, now);
}

std::vector<ServiceInfo> LiveStore::Services(int64_t now) const
{
    std::lock_guard<std::mutex> lock(mtx);
    std::vector<ServiceInfo> out;
    for (const auto& [key, s] : services)
    {
        ServiceInfo i;
        i.kind = (Metrics::Kind)key.first;
        i.port = key.second;
        if (s.bye) { i.state = "stopped"; i.sinceMs = s.byeMs; }
        else if (s.connected && now - s.lastSeenMs < DOWN_MS) { i.state = "up"; i.sinceMs = s.upSinceMs; }
        else { i.state = "down"; i.sinceMs = s.lastSeenMs; }
        i.startedMs = s.hello.startedMs;
        i.restarts = s.restarts;
        i.clientVersion = s.hello.clientVersion;
        i.internalVersion = s.hello.internalVersion;
        i.buildHash = s.hello.buildHash;
        i.build.assign(s.hello.build, strnlen(s.hello.build, sizeof(s.hello.build)));
        i.hasValues = s.hasValues;
        i.lastMs = s.lastMs;
        i.last = s.last;
        out.push_back(i);
    }
    return out;
}

HostInfo LiveStore::Host() const
{
    std::lock_guard<std::mutex> lock(mtx);
    return host;
}

void LiveStore::OnNginx(const Values& v, int64_t now)
{
    std::lock_guard<std::mutex> lock(mtx);
    nginx.hasValues = true;
    nginx.lastMs = now;
    nginx.last = v;
    nginxPoints.push_back({ now, v });
    Trim(nginxPoints, now);
}

HostInfo LiveStore::Nginx() const
{
    std::lock_guard<std::mutex> lock(mtx);
    return nginx;
}

bool LiveStore::History(Metrics::Kind kind, uint16_t port, int64_t sinceMs, Series& out) const
{
    std::lock_guard<std::mutex> lock(mtx);
    const std::deque<Point>* points = nullptr;
    if (kind == Metrics::Kind::Host)
    {
        points = &hostPoints;
    }
    else if (kind == Metrics::Kind::Nginx)
    {
        points = &nginxPoints;
    }
    else
    {
        auto it = services.find({ (uint8_t)kind, port });
        if (it == services.end()) return false;
        points = &it->second.points;
    }
    out = Series{};
    for (const Point& p : *points)
    {
        if (p.t <= sinceMs) continue;
        out.t.push_back(p.t);
        out.v.push_back(p.v);
    }
    out.mx = out.v;   // 毎秒の値は、平均と最大が同じ
    return true;
}

std::vector<uint32_t> LiveStore::LobbyWaits(int64_t sinceMs) const
{
    std::lock_guard<std::mutex> lock(mtx);
    std::vector<uint32_t> out;
    for (const auto& [t, w] : waits)
        if (t > sinceMs) out.push_back(w);
    return out;
}