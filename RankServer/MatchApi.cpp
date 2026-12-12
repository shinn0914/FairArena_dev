/**
 * @file MatchApi.cpp
 * @brief 試合と回線と公平さの API。
 */
#include "MatchApi.h"
#include "Crypto.h"
#include "MatchDb.h"
#include "MatchStore.h"
#include "MetricsDb.h"
#include "Net/GameMode.h"
#include "ReplayDb.h"
#include "httplib.h"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using json = nlohmann::json;

namespace
{
    void Send(httplib::Response& res, int status, const json& body)
    {
        res.status = status;
        res.set_content(body.dump(-1, ' ', false, json::error_handler_t::replace), "application/json; charset=utf-8");
    }

    /// @brief 小数2けたに丸める
    double Round2(double x)
    {
        if (!std::isfinite(x)) return 0.0;
        return std::round(x * 100.0) / 100.0;
    }

    const char* ModeName(int mode)
    {
        switch (mode)
        {
        case 1:  return "team";
        case 2:  return "ffa";
        default: return "duel";
        }
    }

    /// @brief そのモードのチームの数（獲得ラウンドの並びの長さ）
    int TeamCount(int mode)
    {
        return (mode >= 0 && mode <= 2) ? RuleOf((GameMode)mode).teams : 2;
    }

    const char* PhaseName(uint8_t phase)
    {
        switch (phase)
        {
        case MATCH_INTERVAL: return "interval";
        case MATCH_PAUSED:   return "paused";
        default:             return "round";
        }
    }

    const char* SeatStateName(uint8_t s)
    {
        switch (s)
        {
        case SEAT_DROPPED: return "dropped";
        case SEAT_OUT:     return "out";
        case SEAT_LEFT:    return "left";
        default:           return "playing";
        }
    }

    const char* OutcomeName(int o)
    {
        switch (o)
        {
        case OUTCOME_DROPPED: return "dropped";
        case OUTCOME_OUT:     return "out";
        case OUTCOME_KICKED:  return "kicked";
        case OUTCOME_LEFT:    return "left";
        default:              return "played";
        }
    }

    const char* EndReasonName(int r)
    {
        switch (r)
        {
        case END_GRACE:  return "grace";
        case END_OUT:    return "out";
        case END_CLOSED: return "closed";
        case END_VOID:   return "void";     // 段1で外して試合ごと終えた（勝ち負けなし、B2d-1）
        default:         return "score";
        }
    }

    const char* ConnKindName(int k)
    {
        switch (k)
        {
        case CONN_DROP:    return "drop";
        case CONN_BACK:    return "back";
        case CONN_OUT:     return "out";
        case CONN_MIGRATE: return "migrate";
        default:           return "unknown";
        }
    }

    const char* DetectModeName(int mode)
    {
        switch (mode)
        {
        case DETECT_RECORD:  return "record";
        case DETECT_ENFORCE: return "enforce";
        default:             return "off";
        }
    }

    /// @brief 種類ごとの回数（{"pitch": 0, ...}。空きの番号は出さない）
    json DetectCounts(const std::array<int64_t, ADMIN_DETECT_KINDS>& counts)
    {
        json j = json::object();
        for (int k = 0; k < ADMIN_DETECT_KINDS; ++k)
        {
            const AdminDetectKindInfo info = AdminDetectKind(k);
            if (info.stage != 0) j[info.name] = counts[k];
        }
        return j;
    }

    /// @brief 外す線を越えた種類（越えていなければ null）。line は種類 + 1
    json LineName(int line)
    {
        return line >= 1 ? json(AdminDetectKind(line - 1).name) : json(nullptr);
    }

    /// @brief 検知のモードと外す線（数えていなければ null）
    json DetectRulesJson(const AdminDetectRules& r)
    {
        if (r.mode == DETECT_OFF) return nullptr;
        return {
            { "mode", DetectModeName(r.mode) },
            { "speed_limit", r.speedLimit1000 / 1000.0 },
            { "speed_strike_limit", r.speedStrikeLimit },
            { "old_view_limit", r.oldViewLimit },
            { "old_view_window_s", r.oldViewWindowS },
        };
    }

    /// @brief 今の試合の1人分の検知（速さは比べる前なら null）
    json SeatDetectJson(const AdminSeatDetect& d)
    {
        // 詰めた構造体の並びは参照で渡せない（g++）ので、1つずつ写す
        std::array<int64_t, ADMIN_DETECT_KINDS> counts{};
        for (int k = 0; k < ADMIN_DETECT_KINDS; ++k) counts[k] = d.counts[k];
        return {
            { "counts", DetectCounts(counts) },
            { "speed_last", d.speedLast1000 ? json(d.speedLast1000 / 1000.0) : json(nullptr) },
            { "speed_max", d.speedMax1000 ? json(d.speedMax1000 / 1000.0) : json(nullptr) },
            { "speed_strikes", d.speedStrikes },
            { "old_view_in_window", d.oldViewInWindow },
            { "old_view_max", d.oldViewMax },
            { "line", LineName(d.line) },
        };
    }

    /// @brief 終わった試合の1人分の検知（数えていなければ null）
    json PlayerDetectJson(const MatchDb::PlayerRow& p)
    {
        if (!p.detected) return nullptr;
        return {
            { "counts", DetectCounts(p.detect) },
            { "speed_max", p.speedMax > 0 ? json(p.speedMax) : json(nullptr) },
            { "old_view_max", p.oldViewMax },
            { "line", LineName(p.detectLine) },
        };
    }

    /// @brief 検知1件
    json DetectJson(const MatchDb::DetectRow& d)
    {
        return {
            { "ts", d.ts },
            { "port", d.port },
            { "session", std::to_string(d.sessionId) },
            { "match", d.matchId > 0 ? json(d.matchId) : json(nullptr) },
            { "seat", d.seat },
            { "kind", AdminDetectKind(d.kind).name },
            { "stage", d.stage },
            { "line", (d.flags & DETECT_LINE) != 0 },
            { "kicked", (d.flags & DETECT_KICKED) != 0 },
            { "mode", DetectModeName(d.mode) },
            { "bot", (d.seatFlags & SEAT_BOT) != 0 },
            { "relay", (d.seatFlags & SEAT_RELAY) != 0 },
            { "count", d.count },
            { "detail", d.detail },
        };
    }

    /// @brief 検知のまとめの、人かボットの側
    json DetectSideJson(const MatchDb::DetectStats::Side& s)
    {
        json kinds = json::array();
        for (int k = 0; k < ADMIN_DETECT_KINDS; ++k)
        {
            const AdminDetectKindInfo info = AdminDetectKind(k);
            if (info.stage == 0) continue;
            kinds.push_back({ { "kind", info.name }, { "stage", info.stage }, { "count", s.counts[k] },
                              { "seats", s.seatsWith[k] }, { "lines", s.lines[k] } });
        }
        return {
            { "seats", s.seats },
            { "speed_max", s.speedMax > 0 ? json(s.speedMax) : json(nullptr) },
            { "old_view_max", s.oldViewMax },
            { "kinds", kinds },
        };
    }

    /// @brief セッション ID（10進の文字列）を読む。数字だけで 20 けた以内でなければ false
    bool ParseSession(const std::string& s, uint64_t& out)
    {
        if (s.empty() || s.size() > 20) return false;
        for (char c : s)
            if (c < '0' || c > '9') return false;
        errno = 0;
        char* end = nullptr;
        const unsigned long long v = std::strtoull(s.c_str(), &end, 10);
        if (errno != 0 || end == nullptr || *end != '\0') return false;
        out = (uint64_t)v;
        return true;
    }

    /// @brief ?range= の長さ（1h・6h・24h・7d・30d、無ければ 24h）。読めなければ 400 を返して false
    bool ParseSpan(const httplib::Request& req, httplib::Response& res, int64_t& spanMs)
    {
        const std::string r = req.has_param("range") ? req.get_param_value("range") : "24h";
        MetricsDb::Range dr;
        if (r == "1h") { spanMs = 60LL * 60 * 1000; return true; }
        if (MetricsDb::ParseRange(r, dr)) { spanMs = dr.spanMs; return true; }
        Send(res, 400, { { "error", "range" }, { "supported", json::array({ "1h", "6h", "24h", "7d", "30d" }) } });
        return false;
    }

    /// @brief ?limit=（lo〜hi、無ければ def）
    int ParseLimit(const httplib::Request& req, int def, int hi)
    {
        if (!req.has_param("limit")) return def;
        return std::clamp(std::atoi(req.get_param_value("limit").c_str()), 1, hi);
    }

    json TeamRounds(int mode, const uint8_t* rounds)
    {
        json a = json::array();
        for (int t = 0; t < TeamCount(mode) && t < ADMIN_SEATS; ++t) a.push_back(rounds[t]);
        return a;
    }

    json TeamRounds(int mode, const std::array<int, ADMIN_SEATS>& rounds)
    {
        json a = json::array();
        for (int t = 0; t < TeamCount(mode) && t < ADMIN_SEATS; ++t) a.push_back(rounds[t]);
        return a;
    }

    /// @brief 勝ち。チームの番号、引き分けは "draw"、決まらずに閉じたら null
    json Winner(int w)
    {
        if (w == 0xFF) return "draw";
        if (w == WINNER_NONE) return nullptr;
        return w;
    }

    /// @brief 今の試合の1人分。d は検知（数えていなければ nullptr）
    json SeatLiveJson(int seat, const AdminSeatLive& s, const AdminSeatDetect* d)
    {
        json c = nullptr;
        if (s.flags & SEAT_STATS)
        {
            c = {
                { "rtt_ms", s.cRttMs },
                { "down_loss_pct", Round2(s.cInLoss10 / 10.0) },
                { "jitter_ms", Round2(s.cJitter10 / 10.0) },
                { "fps", Round2(s.cFps10 / 10.0) },
                { "tick_rate", Round2(s.cTickRate10 / 10.0) },
            };
        }
        return {
            { "seat", seat },
            { "team", s.team },
            { "state", SeatStateName(s.state) },
            { "alive", s.alive != 0 },
            { "bot", (s.flags & SEAT_BOT) != 0 },
            { "relay", (s.flags & SEAT_RELAY) != 0 },
            { "loopback", (s.flags & SEAT_LOOPBACK) != 0 },
            { "rtt_ms", s.rttMs },
            { "rtt_var_ms", s.rttVarMs },
            { "up_loss_pct", s.upLossPct },
            { "atd_ms", s.atdMs },
            { "queue", s.queue },
            { "starve", s.starve },
            { "hold", s.hold },
            { "kills", s.kills },
            { "deaths", s.deaths },
            { "client", c },
            { "detect", d ? SeatDetectJson(*d) : json(nullptr) },
        };
    }

    /// @brief 今の試合1つ
    json LiveJson(const LiveMatchInfo& m)
    {
        const AdminMatchLive& l = m.live;
        json seats = json::array();
        const bool detecting = l.detectRules.mode != DETECT_OFF;
        for (int i = 0; i < l.seats && i < ADMIN_SEATS; ++i) seats.push_back(SeatLiveJson(i, l.seat[i], detecting ? &l.detect[i] : nullptr));
        std::string map(l.map, strnlen(l.map, sizeof(l.map)));
        return {
            { "session", std::to_string(l.sessionId) },
            { "port", m.port },
            { "mode", ModeName(l.mode) },
            { "map", map },
            { "started", l.startedMs },
            { "last", m.lastMs },
            { "history", m.hasSeries },
            { "phase", PhaseName(l.phase) },
            { "round", l.round },
            { "team_rounds", TeamRounds(l.mode, l.teamRounds) },
            { "round_remain_s", l.roundRemainS },
            { "detect", DetectRulesJson(l.detectRules) },
            { "seats", seats },
        };
    }

    /// @brief 終わった試合の1人分（brief なら一覧に出す分だけ）
    json PlayerJson(const MatchDb::PlayerRow& p, bool brief)
    {
        json j = {
            { "seat", p.seat },
            { "team", p.team },
            { "outcome", OutcomeName(p.outcome) },
            { "bot", (p.flags & SEAT_BOT) != 0 },
            { "relay", (p.flags & SEAT_RELAY) != 0 },
            { "kills", p.kills },
            { "deaths", p.deaths },
            { "rtt_avg_ms", Round2(p.rttAvgMs) },
            { "up_loss_pct", Round2(p.upLossPct) },
            { "down_loss_pct", p.statSeconds > 0 ? json(Round2(p.downLossPct)) : json(nullptr) },
            { "fps_avg", p.statSeconds > 0 ? json(Round2(p.fpsAvg)) : json(nullptr) },
            { "drops", p.drops },
            { "reconnects", p.reconnects },
            { "migrations", p.migrations },
            { "detect", PlayerDetectJson(p) },
        };
        if (brief) return j;
        j["loopback"] = (p.flags & SEAT_LOOPBACK) != 0;
        j["stall_max_ms"] = p.stallMaxMs;
        j["rtt_max_ms"] = Round2(p.rttMaxMs);
        j["jitter_ms"] = p.statSeconds > 0 ? json(Round2(p.jitterMs)) : json(nullptr);
        j["fps_min"] = p.statSeconds > 0 ? json(Round2(p.fpsMin)) : json(nullptr);
        j["stat_seconds"] = p.statSeconds;
        j["atd"] = { { "down_avg_ms", Round2(p.downAvgMs) }, { "atd_avg_ms", Round2(p.atdAvgMs) }, { "engaged_ticks", p.engagedTicks } };
        json rewind = json::array();
        for (int64_t x : p.rewind) rewind.push_back(x);
        j["view"] = {
            { "shots", p.shots }, { "declared", p.declared }, { "clamped", p.clamped },
            { "diff_avg_ticks", Round2(p.viewDiff) }, { "abs_avg_ticks", Round2(p.viewAbs) }, { "rewind", rewind },
        };
        j["guess"] = {
            { "guesses", p.guesses }, { "holds", p.holds }, { "judged", p.judged }, { "move_miss", p.moveMiss },
            { "fire_miss", p.fireMiss }, { "aim_miss", p.aimMiss }, { "aim_err_deg", Round2(p.aimErrDeg) },
        };
        return j;
    }

    /// @brief 終わった試合1つ（full なら人の詳しい中身・組も）
    json MatchJson(const MatchDb::MatchRow& m, bool full)
    {
        json players = json::array();
        for (const auto& p : m.players) players.push_back(PlayerJson(p, !full));
        json j = {
            { "id", m.id },
            { "session", std::to_string(m.sessionId) },
            { "port", m.port },
            { "mode", ModeName(m.mode) },
            { "map", m.map },
            { "started", m.startedMs },
            { "ended", m.endedMs },
            { "duration_s", (m.endedMs - m.startedMs) / 1000 },
            { "end_reason", EndReasonName(m.endReason) },
            { "winner_team", Winner(m.winnerTeam) },
            { "rounds", m.rounds },
            { "team_rounds", TeamRounds(m.mode, m.teamRounds) },
            { "atd_on", m.atdOn },
            { "players", players },
        };
        if (full)
        {
            json pairs = json::array();
            for (const auto& r : m.pairs)
                pairs.push_back({ { "a", r.a }, { "b", r.b }, { "ticks", r.ticks },
                                  { "raw_diff_ms", Round2(r.rawDiffMs) }, { "eff_diff_ms", Round2(r.effDiffMs) } });
            j["pairs"] = pairs;
        }
        return j;
    }

    json ConnJson(const MatchDb::ConnRow& c)
    {
        return {
            { "ts", c.ts },
            { "port", c.port },
            { "session", std::to_string(c.sessionId) },
            { "seat", c.seat },
            { "kind", ConnKindName(c.kind) },
            { "paused", (c.flags & CONN_PAUSED) != 0 },
            { "ip_changed", (c.flags & CONN_IP_CHANGED) != 0 },
            { "relay", (c.flags & CONN_RELAY) != 0 },
            { "quick", (c.flags & CONN_QUICK) != 0 },
            { "kicked", (c.flags & CONN_KICKED) != 0 },
            { "left", (c.flags & CONN_LEFT) != 0 },              // 自分で抜けた（版7）
            { "until_end", (c.flags & CONN_UNTIL_END) != 0 },    // 席を試合の終わりまで空けておく（版7）
            { "value_ms", c.valueMs },
        };
    }

    json ViewJson(const MatchDb::Fairness::View& v)
    {
        json rewind = json::array();
        for (int64_t x : v.rewind) rewind.push_back(x);
        return {
            { "players", v.players }, { "shots", v.shots }, { "declared", v.declared }, { "clamped", v.clamped },
            { "diff_avg_ticks", Round2(v.diffAvg) }, { "abs_avg_ticks", Round2(v.absAvg) }, { "rewind", rewind },
        };
    }

    json AtdJson(const MatchDb::Fairness::Atd& a)
    {
        return { { "ticks", a.ticks }, { "raw_diff_ms", Round2(a.rawDiffMs) }, { "eff_diff_ms", Round2(a.effDiffMs) } };
    }

    /// @brief 4つの段の大きさ（A1）。中身・暗号化の後・ENet の頭込み・回線を流れる大きさ（後ろの2つは見積もり）
    json LayersJson(const MatchDb::TrafficLayers& l)
    {
        return { { "count", l.count }, { "plain", l.plain }, { "sealed", l.sealed }, { "enet", l.enet }, { "wire", l.wire } };
    }

    /// @brief 1人分の通信量（A1）。向きごとに、回数のある種類と合計。届いた UDP は実際の数と大きさ
    json TrafficJson(const MatchDb::TrafficRow& t)
    {
        json j = { { "seat", t.seat },
            { "udp_in", { { "count", t.udpInCount }, { "bytes", t.udpInBytes },
                          { "wire", t.udpInBytes + MatchDb::TRAFFIC_IPUDP_BYTES * t.udpInCount } } } };
        for (int dir = 0; dir < 2; ++dir)
        {
            const auto& cells = (dir == 0) ? t.up : t.down;
            json kinds = json::array();
            MatchDb::TrafficLayers total;
            for (int k = 0; k < ADMIN_TRAFFIC_KINDS; ++k)
            {
                if (cells[k].count == 0) continue;
                const MatchDb::TrafficLayers l = MatchDb::Layers(k, cells[k]);
                total.Add(l);
                json one = LayersJson(l);
                one["kind"] = k;
                kinds.push_back(one);
            }
            j[dir == 0 ? "up" : "down"] = { { "kinds", kinds }, { "total", LayersJson(total) } };
        }
        return j;
    }

    /**
     * @brief 試合のリプレイ（R4）。書かなかった試合は null。available は今落とせるか
     *        （置き場所のあるランクサーバーで、まだ消していない。ファイルがあるかは落とすときに確かめる）
     */
    json ReplayJson(Db& db, int64_t matchId, bool hasDir)
    {
        ReplayDb::ReplayRow r;
        if (!ReplayDb::Load(db, matchId, r)) return nullptr;
        static const char* const S3[] = { "none", "pending", "sent" };
        static const char* const WHY[] = { "", "expired", "cap", "disk", "missing" };
        return {
            { "file", r.file }, { "bytes", r.bytes }, { "created", r.createdAt }, { "keep_until", r.keepUntil },
            { "hold", r.hold }, { "s3", (r.s3 >= 0 && r.s3 <= 2) ? S3[r.s3] : "none" },
            { "deleted", r.deletedAt },
            { "deleted_why", (r.deletedWhy >= 1 && r.deletedWhy <= 4) ? json(WHY[r.deletedWhy]) : json(nullptr) },
            { "available", hasDir && r.deletedAt == 0 },
        };
    }
}

void MatchApi::Register(httplib::Server& svr, const HttpApi::Context& ctx)
{
    if (!ctx.matches) return;
    const HttpApi::Context* c = &ctx;
    const std::string api = HttpApi::PREFIX;

    // 今の試合の一覧（/matches/{番号} より先に登録する。httplib は登録した順に道を比べる）
    svr.Get(api + "/matches/live", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        json list = json::array();
        const auto all = c->matches->List();
        for (const LiveMatchInfo& m : all) list.push_back(LiveJson(m));
        // full：上限に届いている（それより後に始まった試合は出ていない）
        Send(res, 200, { { "now", NowMs() }, { "matches", list }, { "full", all.size() >= MatchStore::MAX_MATCHES },
                         { "limits", { { "matches", MatchStore::MAX_MATCHES }, { "history", MatchStore::MAX_SERIES } } } });
        });

    // 今の試合1つと、1人ずつの推移（申告が届いていない秒は null）
    svr.Get(api + "/matches/live/:sid", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        uint64_t sid = 0;
        const auto it = req.path_params.find("sid");
        if (it == req.path_params.end() || !ParseSession(it->second, sid))
        {
            Send(res, 400, { { "error", "bad_request" } });
            return;
        }
        LiveMatchInfo info;
        std::vector<LivePoint> points;
        if (!c->matches->Detail(sid, info, points))
        {
            Send(res, 404, { { "error", "not_found" } });
            return;
        }
        json t = json::array();
        for (const LivePoint& p : points) t.push_back(p.t);
        json seats = json::array();
        for (int i = 0; i < info.live.seats && i < ADMIN_SEATS; ++i)
        {
            json rtt = json::array(), up = json::array(), atd = json::array(), starve = json::array(), hold = json::array();
            json down = json::array(), jit = json::array(), fps = json::array();
            for (const LivePoint& p : points)
            {
                const AdminSeatLive& s = p.seat[i];
                const bool on = s.state == SEAT_PLAYING;   // 切れている・外れた・抜けた席は線を切る
                rtt.push_back(on ? json(s.rttMs) : json(nullptr));
                up.push_back(s.upLossPct);
                atd.push_back(s.atdMs);
                starve.push_back(s.starve);
                hold.push_back(s.hold);
                const bool st = (s.flags & SEAT_STATS) != 0;
                down.push_back(st ? json(Round2(s.cInLoss10 / 10.0)) : json(nullptr));
                jit.push_back(st ? json(Round2(s.cJitter10 / 10.0)) : json(nullptr));
                fps.push_back(st ? json(Round2(s.cFps10 / 10.0)) : json(nullptr));
            }
            seats.push_back({
                { "rtt_ms", rtt }, { "up_loss_pct", up }, { "down_loss_pct", down }, { "jitter_ms", jit },
                { "fps", fps }, { "atd_ms", atd }, { "starve", starve }, { "hold", hold },
                });
        }
        Send(res, 200, { { "now", NowMs() }, { "match", LiveJson(info) }, { "series", { { "t", t }, { "seats", seats } } } });
        });

    // 終わった試合（新しい順）。?range=（無ければ 24h）・?limit=（1〜500、無ければ 100）
    svr.Get(api + "/matches", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        int64_t span = 0;
        if (!ParseSpan(req, res, span)) return;
        const int limit = ParseLimit(req, 100, 500);
        json list = json::array();
        for (const MatchDb::MatchRow& m : MatchDb::List(c->reader->Get(), NowMs() - span, limit)) list.push_back(MatchJson(m, false));
        Send(res, 200, { { "span_ms", span }, { "matches", list } });
        });

    // 終わった試合1つ（人の詳しい中身・交戦の組・つながりの出来事）
    svr.Get(api + "/matches/:id", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        const auto it = req.path_params.find("id");
        const int64_t id = it != req.path_params.end() ? std::atoll(it->second.c_str()) : 0;
        MatchDb::MatchRow m;
        if (id <= 0 || !MatchDb::Load(c->reader->Get(), id, m))
        {
            Send(res, id <= 0 ? 400 : 404, { { "error", id <= 0 ? "bad_request" : "not_found" } });
            return;
        }
        json j = MatchJson(m, true);
        json conns = json::array();
        for (const MatchDb::ConnRow& e : MatchDb::LoadConnsOf(c->reader->Get(), m.sessionId, m.port)) conns.push_back(ConnJson(e));
        j["connections"] = conns;
        json traffic = json::array();   // 1人ずつの通信量（A1）。版3のゲームサーバーの試合では空
        for (const MatchDb::TrafficRow& t : MatchDb::LoadTrafficOf(c->reader->Get(), id)) traffic.push_back(TrafficJson(t));
        j["traffic"] = traffic;
        j["replay"] = ReplayJson(c->reader->Get(), id, !c->replayDir.empty());   // R4
        Send(res, 200, j);
        });

    // リプレイを落とす（R4・R-5a）：管理者には、検知の記録も入ったそのままのファイル。置き場所のファイルを DB の大きさと指紋で確かめてから返す
    svr.Get(api + "/replays/:id", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        const auto it = req.path_params.find("id");
        const int64_t id = it != req.path_params.end() ? std::atoll(it->second.c_str()) : 0;
        if (id <= 0)
        {
            Send(res, 400, { { "error", "bad_request" } });
            return;
        }
        ReplayDb::ReplayRow rp;
        std::string data;
        const ReplayDb::FileCheck fc = ReplayDb::Load(c->reader->Get(), id, rp) ? ReplayDb::ReadFile(c->replayDir, rp, data) : ReplayDb::FileCheck::Gone;
        if (fc == ReplayDb::FileCheck::Gone)
        {
            Send(res, 404, { { "error", "replay_gone" } });   // 書かなかった・消した
            return;
        }
        if (fc == ReplayDb::FileCheck::Corrupt)
        {
            std::printf("[Rank] リプレイの中身が DB と合いません（試合 %lld、%s）\n", (long long)id, rp.file.c_str());
            Send(res, 500, { { "error", "replay_corrupt" } });
            return;
        }
        res.set_header("Content-Disposition", "attachment; filename=\"" + rp.file + "\"");
        res.set_header("X-Replay-Sha256", Crypto::ToHex(rp.sha256));
        res.set_content(std::move(data), "application/octet-stream");
        });

    // 範囲の中に終わった試合の通信量の、モードごとのまとめ（A1）。?range=（無ければ 24h）
    svr.Get(api + "/traffic", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        int64_t span = 0;
        if (!ParseSpan(req, res, span)) return;
        const MatchDb::TrafficStats s = MatchDb::LoadTrafficStats(c->reader->Get(), NowMs() - span);
        json modes = json::array();
        for (int i = 0; i < (int)s.modes.size(); ++i)
        {
            const MatchDb::TrafficStats::Mode& md = s.modes[i];
            const double perSeatSecond = md.seatSeconds > 0 ? 1.0 / md.seatSeconds : 0.0;
            modes.push_back({ { "mode", ModeName(i) }, { "matches", md.matches }, { "seats", md.seats },
                { "up_bytes_per_s", Round2(md.upWire * perSeatSecond) }, { "down_bytes_per_s", Round2(md.downWire * perSeatSecond) },
                { "match_bytes", md.matches ? (md.upWire + md.downWire) / md.matches : 0 } });
        }
        Send(res, 200, { { "span_ms", span }, { "modes", modes } });
        });

    // 回線と公平さのまとめ
    svr.Get(api + "/fairness", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        int64_t span = 0;
        if (!ParseSpan(req, res, span)) return;
        const MatchDb::Fairness f = MatchDb::LoadFairness(c->reader->Get(), NowMs() - span);
        Send(res, 200, {
            { "span_ms", span },
            { "matches", f.matches },
            { "atd", { { "on", AtdJson(f.atdOn) }, { "off", AtdJson(f.atdOff) } } },
            { "view", { { "humans", ViewJson(f.humans) }, { "bots", ViewJson(f.bots) } } },
            { "guess", {
                { "guesses", f.guesses }, { "holds", f.holds }, { "judged", f.judged }, { "move_miss", f.moveMiss },
                { "fire_miss", f.fireMiss }, { "aim_miss", f.aimMiss }, { "aim_err_deg", Round2(f.aimErrDeg) } } },
            { "net", {
                { "players", f.netPlayers }, { "rtt_avg_ms", Round2(f.rttAvgMs) }, { "up_loss_pct", Round2(f.upLossPct) },
                { "down_loss_pct", Round2(f.downLossPct) }, { "jitter_ms", Round2(f.jitterMs) } } },
            });
        });

    // つながりの出来事のまとめと一覧（新しい順）。?range=（無ければ 24h）・?limit=（1〜1000、無ければ 200）
    svr.Get(api + "/connections", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        int64_t span = 0;
        if (!ParseSpan(req, res, span)) return;
        const int limit = ParseLimit(req, 200, 1000);
        const int64_t since = NowMs() - span;
        const MatchDb::ConnStats s = MatchDb::LoadConnStats(c->reader->Get(), since);
        json events = json::array();
        for (const MatchDb::ConnRow& e : MatchDb::LoadConns(c->reader->Get(), since, limit)) events.push_back(ConnJson(e));
        Send(res, 200, {
            { "span_ms", span },
            { "stats", {
                { "drops", s.drops }, { "drops_paused", s.dropsPaused }, { "backs", s.backs }, { "outs", s.outs },
                { "migrations", s.migrations }, { "ip_changed", s.ipChanged },
                { "back_p50_ms", s.backP50Ms }, { "back_max_ms", s.backMaxMs },
                { "stall_p50_ms", s.stallP50Ms }, { "stall_max_ms", s.stallMaxMs },
                { "seats", s.seats }, { "relay_seats", s.relaySeats } } },
            { "events", events },
            });
        });

    // 検知のまとめと一覧（新しい順、M4b）。?range=（無ければ 24h）・?limit=（1〜1000、無ければ 200）
    svr.Get(api + "/detections", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        int64_t span = 0;
        if (!ParseSpan(req, res, span)) return;
        const int limit = ParseLimit(req, 200, 1000);
        const int64_t since = NowMs() - span;
        const MatchDb::DetectStats s = MatchDb::LoadDetectStats(c->reader->Get(), since);
        json list = json::array();
        for (const MatchDb::DetectRow& d : MatchDb::LoadDetections(c->reader->Get(), since, limit)) list.push_back(DetectJson(d));
        Send(res, 200, {
            { "span_ms", span },
            { "stats", { { "matches", s.matches }, { "humans", DetectSideJson(s.humans) }, { "bots", DetectSideJson(s.bots) } } },
            { "detections", list },
            });
        });

    // 試合1つの1人の検知：記録（古い順）と、今の試合なら今の数と線までの近さ、終わった試合なら終わりの数
    svr.Get(api + "/detections/:sid/:seat", [c](const httplib::Request& req, httplib::Response& res) {
        if (!HttpApi::RequireLogin(*c, req, res)) return;
        uint64_t sid = 0;
        const auto is = req.path_params.find("sid");
        const auto it = req.path_params.find("seat");
        const int seat = (it != req.path_params.end() && it->second.size() == 1) ? it->second[0] - '0' : -1;
        if (is == req.path_params.end() || !ParseSession(is->second, sid) || seat < 0 || seat >= ADMIN_SEATS)
        {
            Send(res, 400, { { "error", "bad_request" } });
            return;
        }
        json j = { { "session", std::to_string(sid) }, { "seat", seat }, { "live", nullptr }, { "match", nullptr } };
        LiveMatchInfo info;
        std::vector<LivePoint> points;
        if (c->matches->Detail(sid, info, points) && seat < info.live.seats)
        {
            const bool detecting = info.live.detectRules.mode != DETECT_OFF;
            j["live"] = { { "port", info.port }, { "rules", DetectRulesJson(info.live.detectRules) },
                          { "detect", detecting ? SeatDetectJson(info.live.detect[seat]) : json(nullptr) } };
        }
        int64_t matchId = 0;
        MatchDb::PlayerRow p;
        if (MatchDb::LoadPlayerOf(c->reader->Get(), sid, seat, matchId, p))
            j["match"] = { { "id", matchId }, { "bot", (p.flags & SEAT_BOT) != 0 }, { "detect", PlayerDetectJson(p) },
                           { "replay", ReplayJson(c->reader->Get(), matchId, !c->replayDir.empty()) } };   // R4
        json list = json::array();
        for (const MatchDb::DetectRow& d : MatchDb::LoadDetectionsOf(c->reader->Get(), sid, seat)) list.push_back(DetectJson(d));
        if (j["live"].is_null() && j["match"].is_null() && list.empty())
        {
            Send(res, 404, { { "error", "not_found" } });
            return;
        }
        j["detections"] = list;
        Send(res, 200, j);
        });
}