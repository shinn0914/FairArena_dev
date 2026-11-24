/**
 * @file MetricsApi.cpp
 * @brief サーバーごとのパフォーマンスの API。
 */
#include "MetricsApi.h"
#include "LiveStore.h"
#include "MetricsDb.h"
#include "Pricing.h"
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
        // 出来事の文はサーバーから届いた物なので、UTF-8 として壊れていても例外にせず「?」に置き換える
        res.set_content(body.dump(-1, ' ', false, json::error_handler_t::replace), "application/json; charset=utf-8");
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

    /// @brief 値の並びの列を、名前ごとの配列にする
    json Columns(Kind kind, const std::vector<Metrics::Values>& rows)
    {
        const auto& names = Metrics::Fields(kind);
        json out = json::object();
        for (size_t i = 0; i < names.size(); ++i)
        {
            json col = json::array();
            for (const auto& v : rows) col.push_back((int)i < v.n ? Round2(v.v[i]) : 0.0);
            out[names[i]] = std::move(col);
        }
        return out;
    }

    /// @brief 履歴を、名前ごとの配列にする（グラフの道具にそのまま渡せる形）。series が平均、max が最大
    json SeriesJson(Kind kind, const Series& s)
    {
        return { { "step_ms", s.stepMs }, { "t", s.t }, { "series", Columns(kind, s.v) }, { "max", Columns(kind, s.mx) } };
    }

    /// @brief 履歴の範囲。1h はメモリの毎秒の値、ほかは DB の 10 秒か 60 秒の値
    struct RangeSpec
    {
        bool memory = true;
        MetricsDb::Range db;
    };

    /// @brief ?range= を読む（無ければ 1h）。読めなければ 400 を返して false
    bool ParseRange(const httplib::Request& req, httplib::Response& res, RangeSpec& out)
    {
        const std::string r = req.has_param("range") ? req.get_param_value("range") : "1h";
        if (r == "1h") { out.memory = true; return true; }
        if (MetricsDb::ParseRange(r, out.db)) { out.memory = false; return true; }
        Send(res, 400, { { "error", "range" }, { "supported", json::array({ "1h", "6h", "24h", "7d", "30d" }) } });
        return false;
    }

    /// @brief 出来事の範囲の長さ（1h・6h・24h・7d・30d、無ければ 24h）。読めなければ 400 を返して false
    bool ParseSpan(const httplib::Request& req, httplib::Response& res, int64_t& spanMs)
    {
        const std::string r = req.has_param("range") ? req.get_param_value("range") : "24h";
        MetricsDb::Range dr;
        if (r == "1h") { spanMs = LiveStore::KEEP_MS; return true; }
        if (MetricsDb::ParseRange(r, dr)) { spanMs = dr.spanMs; return true; }
        Send(res, 400, { { "error", "range" }, { "supported", json::array({ "1h", "6h", "24h", "7d", "30d" }) } });
        return false;
    }

    /// @brief 費用の内訳（USD、小数4けた。A3）
    json CostJson(const Pricing::Cost& x)
    {
        const auto r4 = [](double v) { return std::round(v * 10000.0) / 10000.0; };
        return { { "transfer", r4(x.transfer) }, { "ec2", r4(x.ec2) }, { "ipv4", r4(x.ipv4) }, { "ebs", r4(x.ebs) },
                 { "cpu", r4(x.cpu) }, { "total", r4(x.total) } };
    }

    /// @brief 24時間の平均 CPU（%）。まだ値が無ければ null
    json Cpu24h(const HttpApi::Context& c, int64_t now)
    {
        const double avg = MetricsDb::HostCpuAverage(c.reader->Get(), now - MetricsDb::DAY_MS);
        return avg < 0.0 ? json(nullptr) : json(Round2((float)avg));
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

    // 概要：サービスごとの生死、機械、試合数・人数・並び、CPU の費用、直近24時間の注意と警告の数（証明書は後の段で足す）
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
        const MetricsDb::EventCounts ec = MetricsDb::CountEvents(c->reader->Get(), now - MetricsDb::DAY_MS);
        const HostInfo ng = c->live->Nginx();
        json nginx = nullptr;
        if (ng.hasValues && now - ng.lastMs < LiveStore::DOWN_MS)
            nginx = { { "active", Round2(Value(Kind::Nginx, ng.last, "active")) }, { "requests_ps", Round2(Value(Kind::Nginx, ng.last, "requests_ps")) } };
        Send(res, 200, {
            { "now", now },
            { "services", services },
            { "host", host },
            { "nginx", nginx },
            { "totals", { { "matches", matches }, { "players", players }, { "queued", queued }, { "relay_sessions", relaySessions } } },
                        { "cpu_24h_avg_pct", Cpu24h(*c, now) },
            { "cpu_baseline_pct", MetricsDb::CPU_BASELINE_PCT },
            { "events_24h", { { "warn", ec.warn }, { "alert", ec.alert } } },
            });
        });

    // 機械の今（24時間の平均 CPU と、t3.micro のベースラインも）
    svr.Get(api + "/host/live", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        const int64_t now = NowMs();
        const HostInfo h = c->live->Host();
        json cores = json::array();
        for (float x : h.cores) cores.push_back(Round2(x));
        Send(res, 200, {
            { "now", now },
            { "last", h.lastMs },
            { "values", h.hasValues ? ValuesJson(Kind::Host, h.last) : json(nullptr) },
            { "cores", cores },
            { "cpu_24h_avg_pct", Cpu24h(*c, now) },
            { "cpu_baseline_pct", MetricsDb::CPU_BASELINE_PCT },
            });
        });

    // 機械の履歴（1h は毎秒、6h・24h・7d・30d は DB）
    svr.Get(api + "/host", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        RangeSpec rs;
        if (!ParseRange(req, res, rs)) return;
        const int64_t now = NowMs();
        Series s;
        if (rs.memory) c->live->History(Kind::Host, 0, now - LiveStore::KEEP_MS, s);
        else MetricsDb::LoadSeries(c->reader->Get(), Kind::Host, 0, rs.db, now, s);
        Send(res, 200, SeriesJson(Kind::Host, s));
        });

    // 今月（UTC の暦の月）の転送量と費用の見積もり（A3）。機械の送った量と CPU（60 秒の値）から。料金は Pricing.h
    svr.Get(api + "/cost", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        const int64_t now = NowMs();
        int days = 30;
        const int64_t monthStart = Pricing::MonthStartUtc(now, days);
        const MetricsDb::HostTotals t = MetricsDb::LoadHostTotals(c->reader->Get(), monthStart);
        const double GB = 1024.0 * 1024.0 * 1024.0;
        const double monthHours = days * 24.0;
        const double elapsedHours = (double)(now - monthStart) / 3600000.0;
        const double countedHours = (double)t.seconds / 3600.0;
        const double txGb = t.txBytes / GB;
        // 月末までの見込み：数えた時間の割合で、月の全部に伸ばす（ランクサーバーが止まっていた間や、動き始める前の分もならす）
        const double monthTxGb = countedHours > 0 ? txGb * monthHours / countedHours : 0.0;
        const double cpu = t.cpuAvgPct < 0 ? 0.0 : t.cpuAvgPct;
        const Pricing::Cost soFar = Pricing::Estimate(elapsedHours, monthHours, txGb, cpu, MetricsDb::CPU_BASELINE_PCT);
        const Pricing::Cost month = Pricing::Estimate(monthHours, monthHours, monthTxGb, cpu, MetricsDb::CPU_BASELINE_PCT);
        Send(res, 200, {
            { "checked", Pricing::CHECKED },
            { "now", now },
            { "month_start", monthStart },
            { "days_in_month", days },
            { "first", t.seconds > 0 ? json(t.firstMs) : json(nullptr) },
            { "elapsed_hours", Round2((float)elapsedHours) },
            { "counted_hours", Round2((float)countedHours) },
            { "tx_gb", Round2((float)txGb) },
            { "rx_gb", Round2((float)(t.rxBytes / GB)) },
            { "month_tx_gb", Round2((float)monthTxGb) },
            { "free_gb", Pricing::FREE_TRANSFER_GB },
            { "cpu_avg_pct", t.cpuAvgPct < 0 ? json(nullptr) : json(Round2((float)t.cpuAvgPct)) },
            { "so_far", CostJson(soFar) },
            { "month", CostJson(month) },
            });
        });

    // nginx の今（EC2 だけ。手元では values が null）
    svr.Get(api + "/nginx/live", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        const HostInfo n = c->live->Nginx();
        Send(res, 200, { { "now", NowMs() }, { "last", n.lastMs }, { "values", n.hasValues ? ValuesJson(Kind::Nginx, n.last) : json(nullptr) } });
        });

    // nginx の履歴
    svr.Get(api + "/nginx", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        RangeSpec rs;
        if (!ParseRange(req, res, rs)) return;
        const int64_t now = NowMs();
        Series s;
        if (rs.memory) c->live->History(Kind::Nginx, 0, now - LiveStore::KEEP_MS, s);
        else MetricsDb::LoadSeries(c->reader->Get(), Kind::Nginx, 0, rs.db, now, s);
        Send(res, 200, SeriesJson(Kind::Nginx, s));
        });

    // サービス全部の今（?kind= で絞る）
    svr.Get(api + "/services/live", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        Kind kind = Kind::GameServer;
        const bool filter = req.has_param("kind");
        if (filter && (!Metrics::KindFromName(req.get_param_value("kind"), kind) || kind == Kind::Host || kind == Kind::Nginx))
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

    // ロビーの待ち時間（並んでから組めるまで）の、範囲の中の中央値と 95%（DB から）
    svr.Get(api + "/lobby", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        int64_t span = 0;
        if (!ParseSpan(req, res, span)) return;
        const auto waits = MetricsDb::LoadWaits(c->reader->Get(), NowMs() - span);
        Send(res, 200, {
            { "span_ms", span },
            { "waits", { { "count", waits.size() }, { "p50_ms", Percentile(waits, 0.5) }, { "p95_ms", Percentile(waits, 0.95) } } },
            });
        });

    // 出来事（新しい順）。?range= の長さ（無ければ 24h）・?level=（0 情報・1 注意・2 警告、それ以上を返す）・?limit=（1〜1000）
    svr.Get(api + "/events", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        int64_t span = 0;
        if (!ParseSpan(req, res, span)) return;
        int level = 0, limit = 200;
        if (req.has_param("level")) level = std::clamp(std::atoi(req.get_param_value("level").c_str()), 0, 2);
        if (req.has_param("limit")) limit = std::clamp(std::atoi(req.get_param_value("limit").c_str()), 1, 1000);
        json rows = json::array();
        for (const EventRow& e : MetricsDb::LoadEvents(c->reader->Get(), NowMs() - span, level, limit))
            rows.push_back({ { "ts", e.ts }, { "source", e.source }, { "level", e.level }, { "code", e.code }, { "text", e.text } });
        Send(res, 200, { { "events", rows } });
        });

    // サービス1つの履歴（1h は毎秒、6h・24h・7d・30d は DB。DB の範囲は、ランクサーバーを起動し直す前の分も読める）
    svr.Get(api + "/services/:kind/:port", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        Kind kind;
        const auto ki = req.path_params.find("kind");
        const auto pi = req.path_params.find("port");
        const int port = pi != req.path_params.end() ? std::atoi(pi->second.c_str()) : 0;
        if (ki == req.path_params.end() || !Metrics::KindFromName(ki->second, kind) || kind == Kind::Host || kind == Kind::Nginx ||
            port <= 0 || port > 65535)
        {
            Send(res, 400, { { "error", "bad_request" } });
            return;
        }
        RangeSpec rs;
        if (!ParseRange(req, res, rs)) return;
        const int64_t now = NowMs();
        Series s;
        if (!rs.memory)
            MetricsDb::LoadSeries(c->reader->Get(), kind, (uint16_t)port, rs.db, now, s);
        else if (!c->live->History(kind, (uint16_t)port, now - LiveStore::KEEP_MS, s))
        {
            Send(res, 404, { { "error", "not_found" } });
            return;
        }
        json j = SeriesJson(kind, s);
        j["kind"] = Metrics::KindName(kind);
        j["port"] = port;
        Send(res, 200, j);
        });
}