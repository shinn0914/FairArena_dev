/**
 * @file MetricsApi.cpp
 * @brief サーバーごとのパフォーマンスの API。
 */
#include "MetricsApi.h"
#include "LiveStore.h"
#include "httplib.h"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using json = nlohmann::json;

namespace
{
    using Metrics::Kind;

    void Send(httplib::Response& res, int status, const json& body)
    {
        res.status = status;
        res.set_content(body.dump(), "application/json; charset=utf-8");
    }

    /// @brief 小数2けたに丸める（JSON を短くする。float のまま出すと 1.2000000476837158 のようになる）
    double Round2(float x)
    {
        if (!std::isfinite(x)) return 0.0;
        return std::round((double)x * 100.0) / 100.0;
    }

    /// @brief 値を名前つきの JSON にする
    json ValuesJson(Kind kind, const Metrics::Values& v)
    {
        const auto& names = Metrics::Fields(kind);
        json o = json::object();
        for (size_t i = 0; i < names.size() && (int)i < v.n; ++i) o[names[i]] = Round2(v.v[i]);
        return o;
    }

    /// @brief 名前の値（無ければ 0）
    float Value(Kind kind, const Metrics::Values& v, const char* name)
    {
        const auto& names = Metrics::Fields(kind);
        for (size_t i = 0; i < names.size() && (int)i < v.n; ++i)
            if (names[i] == name) return v.v[i];
        return 0.0f;
    }

    json ServiceJson(const ServiceInfo& s)
    {
        char hash[16];
        std::snprintf(hash, sizeof(hash), "%08X", (unsigned)s.buildHash);
        return {
            { "kind", Metrics::KindName(s.kind) },
            { "port", s.port },
            { "state", s.state },
            { "since", s.sinceMs },
            { "started", s.startedMs },
            { "restarts", s.restarts },
            { "client_version", s.clientVersion },
            { "internal_version", s.internalVersion },
            { "build_hash", hash },
            { "build", s.build },
            { "last", s.lastMs },
            { "values", s.hasValues ? ValuesJson(s.kind, s.last) : json(nullptr) },
        };
    }

    json ServicesJson(const std::vector<ServiceInfo>& list, bool filter, Kind kind)
    {
        json a = json::array();
        for (const auto& s : list)
            if (!filter || s.kind == kind) a.push_back(ServiceJson(s));
        return a;
    }

    /// @brief 履歴を、名前ごとの配列にする（グラフの道具にそのまま渡せる形）
    json SeriesJson(Kind kind, const Series& s)
    {
        const auto& names = Metrics::Fields(kind);
        json series = json::object();
        for (size_t i = 0; i < names.size(); ++i)
        {
            json col = json::array();
            for (const auto& v : s.v) col.push_back((int)i < v.n ? Round2(v.v[i]) : 0.0);
            series[names[i]] = std::move(col);
        }
        return { { "step_ms", s.stepMs }, { "t", s.t }, { "series", std::move(series) } };
    }

    /// @brief ?range= を読む。今の版は 1h だけ。読めなければ 400 を返して false
    bool ParseRange(const httplib::Request& req, httplib::Response& res, int64_t& sinceMs)
    {
        const std::string r = req.has_param("range") ? req.get_param_value("range") : "1h";
        if (r != "1h")
        {
            Send(res, 400, { { "error", "range" }, { "supported", json::array({ "1h" }) } });
            return false;
        }
        sinceMs = NowMs() - LiveStore::KEEP_MS;
        return true;
    }

    /// @brief 近い順位の方法で、p（0〜1）の位置の値
    uint32_t Percentile(std::vector<uint32_t> v, double p)
    {
        if (v.empty()) return 0;
        std::sort(v.begin(), v.end());
        size_t i = (size_t)std::ceil(p * (double)v.size());
        if (i > 0) --i;
        return v[std::min(i, v.size() - 1)];
    }
}

void MetricsApi::Register(httplib::Server& svr, const HttpApi::Context& ctx)
{
    if (!ctx.live) return;
    const HttpApi::Context* c = &ctx;
    const std::string api = HttpApi::PREFIX;

    // 概要：サービスごとの生死、機械、試合数・人数・並び（検知・警告・証明書は後の段で足す）
    svr.Get(api + "/summary/live", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        const int64_t now = NowMs();
        const auto list = c->live->Services(now);
        json services = json::array();
        double matches = 0, players = 0, queued = 0, relaySessions = 0;
        for (const auto& s : list)
        {
            services.push_back({
                { "kind", Metrics::KindName(s.kind) },
                { "port", s.port },
                { "state", s.state },
                { "since", s.sinceMs },
                { "restarts", s.restarts },
                { "cpu_pct", s.hasValues ? Round2(s.last.v[0]) : 0.0 },
                { "rss_mb", s.hasValues ? Round2(s.last.v[1]) : 0.0 },
                });
            if (s.state != "up" || !s.hasValues) continue;
            switch (s.kind)
            {
            case Kind::GameServer:
                matches += Value(s.kind, s.last, "sessions");
                players += Value(s.kind, s.last, "players");
                break;
            case Kind::Lobby:
                queued += Value(s.kind, s.last, "queued_duel") + Value(s.kind, s.last, "queued_team") +
                    Value(s.kind, s.last, "queued_ffa");
                break;
            case Kind::Relay:
                relaySessions += Value(s.kind, s.last, "sessions");
                break;
            default:
                break;
            }
        }
        const HostInfo h = c->live->Host();
        json host = nullptr;
        if (h.hasValues)
        {
            host = {
                { "cpu_pct", Round2(Value(Kind::Host, h.last, "cpu_pct")) },
                { "mem_used_mb", Round2(Value(Kind::Host, h.last, "mem_used_mb")) },
                { "mem_total_mb", Round2(Value(Kind::Host, h.last, "mem_total_mb")) },
                { "disk_free_mb", Round2(Value(Kind::Host, h.last, "disk_free_mb")) },
                { "disk_total_mb", Round2(Value(Kind::Host, h.last, "disk_total_mb")) },
            };
        }
        Send(res, 200, {
            { "now", now },
            { "services", services },
            { "host", host },
            { "totals", { { "matches", matches }, { "players", players }, { "queued", queued }, { "relay_sessions", relaySessions } } },
            });
        });

    // 機械の今
    svr.Get(api + "/host/live", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        const HostInfo h = c->live->Host();
        json cores = json::array();
        for (float x : h.cores) cores.push_back(Round2(x));
        Send(res, 200, {
            { "now", NowMs() },
            { "last", h.lastMs },
            { "values", h.hasValues ? ValuesJson(Kind::Host, h.last) : json(nullptr) },
            { "cores", cores },
            });
        });

    // 機械の毎秒の値
    svr.Get(api + "/host", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        int64_t since = 0;
        if (!ParseRange(req, res, since)) return;
        Series s;
        c->live->History(Kind::Host, 0, since, s);
        Send(res, 200, SeriesJson(Kind::Host, s));
        });

    // サービス全部の今（?kind= で絞る）
    svr.Get(api + "/services/live", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        Kind kind = Kind::GameServer;
        const bool filter = req.has_param("kind");
        if (filter && (!Metrics::KindFromName(req.get_param_value("kind"), kind) || kind == Kind::Host))
        {
            Send(res, 400, { { "error", "kind" } });
            return;
        }
        Send(res, 200, { { "now", NowMs() }, { "services", ServicesJson(c->live->Services(NowMs()), filter, kind) } });
        });

    // 種類ごとの今。道の名前は設計書のとおり
    const std::pair<const char*, Kind> perKind[] = {
        { "/gameservers/live", Kind::GameServer },
        { "/matchmaker/live", Kind::MatchMaker },
        { "/relay/live", Kind::Relay },
    };
    for (const auto& [path, kind] : perKind)
    {
        const Kind k = kind;
        svr.Get(api + path, [c, k](const httplib::Request& req, httplib::Response& res) {
            if (!HttpApi::RequireLogin(*c, req, res)) return;
            Send(res, 200, { { "now", NowMs() }, { "services", ServicesJson(c->live->Services(NowMs()), true, k) } });
            });
    }

    // ロビーの今と、直近1時間の待ち時間（並んでから組めるまで）
    svr.Get(api + "/lobby/live", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        const int64_t now = NowMs();
        const auto waits = c->live->LobbyWaits(now - LiveStore::KEEP_MS);
        Send(res, 200, {
            { "now", now },
            { "services", ServicesJson(c->live->Services(now), true, Kind::Lobby) },
            { "waits_1h", { { "count", waits.size() }, { "p50_ms", Percentile(waits, 0.5) }, { "p95_ms", Percentile(waits, 0.95) } } },
            });
        });

    // サービス1つの毎秒の値
    svr.Get(api + "/services/:kind/:port", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        Kind kind;
        const auto ki = req.path_params.find("kind");
        const auto pi = req.path_params.find("port");
        const int port = pi != req.path_params.end() ? std::atoi(pi->second.c_str()) : 0;
        if (ki == req.path_params.end() || !Metrics::KindFromName(ki->second, kind) || kind == Kind::Host ||
            port <= 0 || port > 65535)
        {
            Send(res, 400, { { "error", "bad_request" } });
            return;
        }
        int64_t since = 0;
        if (!ParseRange(req, res, since)) return;
        Series s;
        if (!c->live->History(kind, (uint16_t)port, since, s)) { Send(res, 404, { { "error", "not_found" } }); return; }
        json j = SeriesJson(kind, s);
        j["kind"] = Metrics::KindName(kind);
        j["port"] = port;
        Send(res, 200, j);
        });
}