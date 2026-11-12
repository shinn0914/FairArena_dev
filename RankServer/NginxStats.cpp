/**
 * @file NginxStats.cpp
 * @brief nginx の状態の口を読む。
 */
#include "NginxStats.h"
#include "httplib.h"
#include <chrono>
#include <cstdlib>
#include <cstring>

namespace
{
    int64_t SteadyMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    /// @brief text の中の key の後ろの数。無ければ false
    bool NumberAfter(const std::string& text, const char* key, uint64_t& out)
    {
        const size_t p = text.find(key);
        if (p == std::string::npos) return false;
        const char* s = text.c_str() + p + std::strlen(key);
        char* end = nullptr;
        out = std::strtoull(s, &end, 10);
        return end != s;
    }
}

NginxStats::NginxStats(const std::string& url)
{
    // "http://127.0.0.1:8081/nginx_status" → 相手 "http://127.0.0.1:8081" と道 "/nginx_status"
    const std::string scheme = "http://";
    if (url.rfind(scheme, 0) != 0) return;
    const size_t slash = url.find('/', scheme.size());
    if (slash == std::string::npos || slash == scheme.size()) return;
    base = url.substr(0, slash);
    path = url.substr(slash);
}

bool NginxStats::Parse(const std::string& body, Raw& out)
{
    // Active connections: 2
    // server accepts handled requests
    //  10 10 15
    // Reading: 0 Writing: 1 Waiting: 1
    Raw r;
    if (!NumberAfter(body, "Active connections:", r.active)) return false;
    const size_t p = body.find("requests");
    if (p == std::string::npos) return false;
    const char* s = body.c_str() + p + std::strlen("requests");
    char* end = nullptr;
    r.accepts = std::strtoull(s, &end, 10);
    if (end == s) return false;
    s = end;
    r.handled = std::strtoull(s, &end, 10);
    if (end == s) return false;
    s = end;
    r.requests = std::strtoull(s, &end, 10);
    if (end == s) return false;
    if (!NumberAfter(body, "Reading:", r.reading) || !NumberAfter(body, "Writing:", r.writing) ||
        !NumberAfter(body, "Waiting:", r.waiting))
        return false;
    out = r;
    return true;
}

Metrics::Values NginxStats::Compute(const Raw& prev, const Raw& now, double sec, bool hasPrev)
{
    // 数え物は nginx が起動し直すと 0 に戻るので、減ったときは 0 にする
    auto rate = [&](uint64_t a, uint64_t b) { return (hasPrev && sec > 0.0 && b >= a) ? (double)(b - a) / sec : 0.0; };
    const double vals[] = { (double)now.active, (double)now.reading, (double)now.writing, (double)now.waiting,
                            rate(prev.accepts, now.accepts), rate(prev.requests, now.requests) };
    Metrics::Values v;
    for (double x : vals) v.v[v.n++] = (float)x;
    return v;
}

bool NginxStats::Sample(Metrics::Values& out)
{
    if (!Valid()) return false;
    httplib::Client cli(base);
    cli.set_connection_timeout(0, 200000);   // 同じ機械の中なので、すぐ返らなければ止まっているとみなす
    cli.set_read_timeout(0, 300000);
    auto res = cli.Get(path);
    Raw raw;
    if (!res || res->status != 200 || !Parse(res->body, raw)) return false;
    const int64_t now = SteadyMs();
    out = Compute(prev, raw, (now - prevMs) / 1000.0, hasPrev);
    prev = raw;
    prevMs = now;
    hasPrev = true;
    return true;
}