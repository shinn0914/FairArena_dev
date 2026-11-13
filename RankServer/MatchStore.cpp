/**
 * @file MatchStore.cpp
 * @brief 今の試合をメモリに持つ。
 */
#include "MatchStore.h"
#include <algorithm>
#include <cstring>

bool MatchStore::OnLive(uint16_t port, const AdminMatchLive& m, int64_t now)
{
    std::lock_guard<std::mutex> lock(mtx);
    auto it = matches.find(m.sessionId);
    if (it == matches.end())
    {
        if (matches.size() >= MAX_MATCHES) return false;
        // 推移を持つのは、空きがある間に始まった試合だけ（後から空いても、途中からは持たない）
        size_t withSeries = 0;
        for (const auto& [id, x] : matches) if (x.info.hasSeries) ++withSeries;
        it = matches.emplace(m.sessionId, Match{}).first;
        it->second.info.hasSeries = withSeries < MAX_SERIES;
    }
    Match& x = it->second;
    x.info.port = port;
    x.info.lastMs = now;
    x.info.live = m;

    if (!x.info.hasSeries) return true;
    LivePoint p;
    p.t = now;
    std::memcpy(p.seat, m.seat, sizeof(p.seat));
    x.points.push_back(p);
    while (x.points.size() > MAX_POINTS) x.points.pop_front();
    return true;
}

void MatchStore::OnSummary(uint64_t sessionId)
{
    std::lock_guard<std::mutex> lock(mtx);
    matches.erase(sessionId);
}

void MatchStore::Tick(int64_t now)
{
    std::lock_guard<std::mutex> lock(mtx);
    for (auto it = matches.begin(); it != matches.end(); )
    {
        if (now - it->second.info.lastMs > STALE_MS) it = matches.erase(it);
        else ++it;
    }
}

std::vector<LiveMatchInfo> MatchStore::List() const
{
    std::vector<LiveMatchInfo> out;
    {
        std::lock_guard<std::mutex> lock(mtx);
        out.reserve(matches.size());
        for (const auto& [id, x] : matches) out.push_back(x.info);
    }
    std::sort(out.begin(), out.end(), [](const LiveMatchInfo& a, const LiveMatchInfo& b) {
        return a.live.startedMs < b.live.startedMs;
        });
    return out;
}

bool MatchStore::Detail(uint64_t sessionId, LiveMatchInfo& info, std::vector<LivePoint>& points) const
{
    std::lock_guard<std::mutex> lock(mtx);
    const auto it = matches.find(sessionId);
    if (it == matches.end()) return false;
    info = it->second.info;
    points.assign(it->second.points.begin(), it->second.points.end());
    return true;
}