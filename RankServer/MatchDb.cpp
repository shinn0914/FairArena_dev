/**
 * @file MatchDb.cpp
 * @brief 終わった試合とつながりの出来事を DB に残す・読む。
 */
#include "MatchDb.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
    /// @brief 固定長の欄から、ASCII の見える字だけを文字列にする
    std::string Ascii(const char* p, size_t cap)
    {
        std::string s;
        for (size_t i = 0; i < cap && p[i] != '\0'; ++i)
        {
            const unsigned char c = (unsigned char)p[i];
            if (c >= 0x20 && c < 0x7F) s.push_back((char)c);
        }
        return s;
    }

    /// @brief 巻き戻しの分かれ方を BLOB（uint32 の並び）に・BLOB から
    std::vector<uint8_t> PackRewind(const std::array<int64_t, ADMIN_REWIND_BUCKETS>& r)
    {
        uint32_t v[ADMIN_REWIND_BUCKETS];
        for (int i = 0; i < ADMIN_REWIND_BUCKETS; ++i)
            v[i] = (uint32_t)std::clamp<int64_t>(r[i], 0, 0xFFFFFFFFLL);
        std::vector<uint8_t> b(sizeof(v));
        std::memcpy(b.data(), v, sizeof(v));
        return b;
    }
    std::array<int64_t, ADMIN_REWIND_BUCKETS> UnpackRewind(const std::vector<uint8_t>& b)
    {
        std::array<int64_t, ADMIN_REWIND_BUCKETS> r{};
        const size_t n = std::min<size_t>(b.size() / sizeof(uint32_t), ADMIN_REWIND_BUCKETS);
        for (size_t i = 0; i < n; ++i)
        {
            uint32_t x;
            std::memcpy(&x, b.data() + i * sizeof(uint32_t), sizeof(x));
            r[i] = x;
        }
        return r;
    }

    /// @brief 検知の数を BLOB（uint32 の並び）に（数えていない席は書くときに NULL にする）
    std::vector<uint8_t> PackDetect(const MatchDb::PlayerRow& p)
    {
        uint32_t v[ADMIN_DETECT_KINDS];
        for (int i = 0; i < ADMIN_DETECT_KINDS; ++i)
            v[i] = (uint32_t)std::clamp<int64_t>(p.detect[i], 0, 0xFFFFFFFFLL);
        std::vector<uint8_t> b(sizeof(v));
        std::memcpy(b.data(), v, sizeof(v));
        return b;
    }

    /// @brief BLOB から。NULL（空）なら数えていない
    void UnpackDetect(const std::vector<uint8_t>& b, MatchDb::PlayerRow& p)
    {
        p.detected = !b.empty();
        const size_t n = std::min<size_t>(b.size() / sizeof(uint32_t), ADMIN_DETECT_KINDS);
        for (size_t i = 0; i < n; ++i)
        {
            uint32_t x;
            std::memcpy(&x, b.data() + i * sizeof(uint32_t), sizeof(x));
            p.detect[i] = x;
        }
    }

    /// @brief 通信量の種類ごとの（回数, 中身のバイト）を BLOB に・BLOB から（A1）
    using TrafficCells = std::array<AdminTrafficCell, ADMIN_TRAFFIC_KINDS>;
    std::vector<uint8_t> PackCells(const TrafficCells& c)
    {
        std::vector<uint8_t> b(sizeof(TrafficCells));
        std::memcpy(b.data(), c.data(), b.size());
        return b;
    }
    TrafficCells UnpackCells(const std::vector<uint8_t>& b)
    {
        TrafficCells c{};
        std::memcpy(c.data(), b.data(), std::min(b.size(), sizeof(TrafficCells)));
        return c;
    }

    /// @brief match_players の列（読むときと書くときで同じ並び。match_id は書くときだけ前に付ける）
    const char* const PLAYER_COLS =
        "seat, team, flags, outcome, kills, deaths, drops, reconnects, migrations, stall_max_ms, "
        "rtt_avg_ms, rtt_max_ms, up_loss_pct, down_loss_pct, jitter_ms, fps_avg, fps_min, stat_seconds, "
        "down_avg_ms, atd_avg_ms, engaged_ticks, shots, declared, clamped, view_diff, view_abs, rewind, "
        "guesses, holds, judged, move_miss, fire_miss, aim_miss, aim_err_deg, "
        "detect_counts, speed_max, old_view_max, detect_line, "
        "damage, hits, head_hits, fired, assists, first_kills, rounds_in, rounds_survived, gone_lead, gone_round";
    constexpr int PLAYER_COL_COUNT = 48;

    /// @brief matches の列（id を先頭に読む）
    const char* const MATCH_COLS =
        "id, session_id, port, mode, map, started_at, ended_at, end_reason, winner_team, rounds, team_rounds, atd_on, seats";

    MatchDb::PlayerRow ReadPlayer(const Stmt& st, int c)
    {
        MatchDb::PlayerRow p;
        p.seat = (int)st.Int64(c + 0);
        p.team = (int)st.Int64(c + 1);
        p.flags = (int)st.Int64(c + 2);
        p.outcome = (int)st.Int64(c + 3);
        p.kills = (int)st.Int64(c + 4);
        p.deaths = (int)st.Int64(c + 5);
        p.drops = (int)st.Int64(c + 6);
        p.reconnects = (int)st.Int64(c + 7);
        p.migrations = (int)st.Int64(c + 8);
        p.stallMaxMs = (int)st.Int64(c + 9);
        p.rttAvgMs = st.Double(c + 10);
        p.rttMaxMs = st.Double(c + 11);
        p.upLossPct = st.Double(c + 12);
        p.downLossPct = st.Double(c + 13);
        p.jitterMs = st.Double(c + 14);
        p.fpsAvg = st.Double(c + 15);
        p.fpsMin = st.Double(c + 16);
        p.statSeconds = (int)st.Int64(c + 17);
        p.downAvgMs = st.Double(c + 18);
        p.atdAvgMs = st.Double(c + 19);
        p.engagedTicks = st.Int64(c + 20);
        p.shots = st.Int64(c + 21);
        p.declared = st.Int64(c + 22);
        p.clamped = st.Int64(c + 23);
        p.viewDiff = st.Double(c + 24);
        p.viewAbs = st.Double(c + 25);
        p.rewind = UnpackRewind(st.Blob(c + 26));
        p.guesses = st.Int64(c + 27);
        p.holds = st.Int64(c + 28);
        p.judged = st.Int64(c + 29);
        p.moveMiss = st.Int64(c + 30);
        p.fireMiss = st.Int64(c + 31);
        p.aimMiss = st.Int64(c + 32);
        p.aimErrDeg = st.Double(c + 33);
        UnpackDetect(st.Blob(c + 34), p);
        p.speedMax = st.Double(c + 35);
        p.oldViewMax = (int)st.Int64(c + 36);
        p.detectLine = (int)st.Int64(c + 37);
        // 成績（表の版9）。NULL は版5までのゲームサーバーの試合
        p.hasResult = !st.IsNull(c + 38);
        if (p.hasResult)
        {
            p.damage = (int)st.Int64(c + 38);
            p.hits = (int)st.Int64(c + 39);
            p.headHits = (int)st.Int64(c + 40);
            p.fired = (int)st.Int64(c + 41);
            p.assists = (int)st.Int64(c + 42);
            p.firstKills = (int)st.Int64(c + 43);
            p.roundsIn = (int)st.Int64(c + 44);
            p.roundsSurvived = (int)st.Int64(c + 45);
            if (!st.IsNull(c + 47))
            {
                p.goneLead = (int)st.Int64(c + 46);
                p.goneRound = (int)st.Int64(c + 47);
            }
        }
        return p;
    }

    MatchDb::MatchRow ReadMatch(const Stmt& st)
    {
        MatchDb::MatchRow m;
        m.id = st.Int64(0);
        m.sessionId = MatchDb::FromDb(st.Int64(1));
        m.port = (int)st.Int64(2);
        m.mode = (int)st.Int64(3);
        m.map = st.Text(4);
        m.startedMs = st.Int64(5);
        m.endedMs = st.Int64(6);
        m.endReason = (int)st.Int64(7);
        m.winnerTeam = (int)st.Int64(8);
        m.rounds = (int)st.Int64(9);
        const std::vector<uint8_t> tr = st.Blob(10);
        for (size_t t = 0; t < tr.size() && t < (size_t)ADMIN_SEATS; ++t) m.teamRounds[t] = tr[t];
        m.atdOn = st.Int64(11) != 0;
        m.seats = (int)st.Int64(12);
        return m;
    }

    void LoadPlayers(Db& db, MatchDb::MatchRow& m)
    {
        const std::string sql = std::string("SELECT ") + PLAYER_COLS + " FROM match_players WHERE match_id = ? ORDER BY seat";
        Stmt st = db.Prepare(sql.c_str());
        st.Bind(1, m.id);
        while (st.Step()) m.players.push_back(ReadPlayer(st, 0));
    }

    /// @brief 近い順位の方法で、p（0〜1）の位置の値
    int64_t Percentile(std::vector<int64_t> v, double p)
    {
        if (v.empty()) return 0;
        std::sort(v.begin(), v.end());
        size_t i = (size_t)std::ceil(p * (double)v.size());
        if (i > 0) --i;
        return v[std::min(i, v.size() - 1)];
    }
}

namespace MatchDb
{
    int64_t ToDb(uint64_t v)
    {
        int64_t s;
        std::memcpy(&s, &v, sizeof(s));
        return s;
    }

    uint64_t FromDb(int64_t v)
    {
        uint64_t u;
        std::memcpy(&u, &v, sizeof(u));
        return u;
    }

    MatchRow FromSummary(uint16_t port, const AdminMatchSummary& s, bool hasResult)
    {
        MatchRow m;
        m.sessionId = s.sessionId;
        m.port = port;
        m.mode = s.mode;
        m.map = Ascii(s.map, sizeof(s.map));
        m.startedMs = s.startedMs;
        m.endedMs = s.endedMs;
        m.endReason = s.endReason;
        m.winnerTeam = s.winnerTeam;
        m.rounds = s.rounds;
        for (int t = 0; t < ADMIN_SEATS; ++t) m.teamRounds[t] = s.teamRounds[t];
        m.atdOn = s.atdOn != 0;
        m.seats = std::min<int>(s.seats, ADMIN_SEATS);
        for (int i = 0; i < m.seats; ++i)
        {
            const AdminSeatSummary& a = s.seat[i];
            PlayerRow p;
            p.seat = i;
            p.team = a.team;
            p.flags = a.flags;
            p.outcome = a.outcome;
            p.kills = a.kills;
            p.deaths = a.deaths;
            p.drops = a.drops;
            p.reconnects = a.reconnects;
            p.migrations = a.migrations;
            p.stallMaxMs = a.stallMaxMs;
            p.rttAvgMs = a.rttAvgMs;
            p.rttMaxMs = a.rttMaxMs;
            p.upLossPct = a.upLossAvg10 / 10.0;
            p.downLossPct = a.cInLossAvg10 / 10.0;
            p.jitterMs = a.cJitterAvg10 / 10.0;
            p.fpsAvg = a.cFpsAvg10 / 10.0;
            p.fpsMin = a.cFpsMin10 / 10.0;
            p.statSeconds = a.statSeconds;
            p.downAvgMs = a.downAvgMs;
            p.atdAvgMs = a.atdAvgMs;
            p.engagedTicks = a.engagedTicks;
            p.shots = a.shots;
            p.declared = a.declared;
            p.clamped = a.clamped;
            p.viewDiff = a.viewDiff100 / 100.0;
            p.viewAbs = a.viewAbs100 / 100.0;
            for (int b = 0; b < ADMIN_REWIND_BUCKETS; ++b) p.rewind[b] = a.rewind[b];
            p.guesses = a.guesses;
            p.holds = a.holds;
            p.judged = a.judged;
            p.moveMiss = a.moveMiss;
            p.fireMiss = a.fireMiss;
            p.aimMiss = a.aimMiss;
            p.aimErrDeg = a.aimErr100 / 100.0;
            // 検知（版3のゲームサーバーで、--detect が off でないときだけ。版2のサーバーからは 0 のまま届く）
            if (s.detectRules.mode != DETECT_OFF)
            {
                const AdminSeatDetect& d = s.detect[i];
                p.detected = true;
                for (int k = 0; k < ADMIN_DETECT_KINDS; ++k) p.detect[k] = d.counts[k];
                p.speedMax = d.speedMax1000 / 1000.0;
                p.oldViewMax = d.oldViewMax;
                p.detectLine = d.line;
            }
            // 成績（版6のゲームサーバーだけ、B2d-1）
            if (hasResult)
            {
                const AdminSeatResult& g = s.result[i];
                p.hasResult = true;
                p.damage = g.damage;
                p.hits = g.hits;
                p.headHits = g.headHits;
                p.fired = g.fired;
                p.assists = g.assists;
                p.firstKills = g.firstKills;
                p.roundsIn = g.roundsIn;
                p.roundsSurvived = g.roundsSurvived;
                if (g.goneRound != GONE_NEVER)
                {
                    p.goneLead = g.goneLead;
                    p.goneRound = g.goneRound;
                }
            }
            m.players.push_back(p);
        }
        for (int k = 0; k < s.pairCount && k < ADMIN_PAIRS; ++k)
        {
            const AdminAtdPair& a = s.pairs[k];
            PairRow r;
            r.a = a.a;
            r.b = a.b;
            r.ticks = a.ticks;
            r.rawDiffMs = a.rawDiff10 / 10.0;
            r.effDiffMs = a.effDiff10 / 10.0;
            m.pairs.push_back(r);
        }
        return m;
    }

    ConnRow FromConn(uint16_t port, const AdminConnEvent& e)
    {
        ConnRow c;
        c.ts = e.ts;
        c.port = port;
        c.sessionId = e.sessionId;
        c.seat = e.seat;
        c.kind = e.kind;
        c.flags = e.flags;
        c.valueMs = e.valueMs;
        return c;
    }

    DetectRow FromDetection(uint16_t port, const AdminDetection& d)
    {
        DetectRow r;
        r.ts = d.ts;
        r.port = port;
        r.sessionId = d.sessionId;
        r.seat = d.seat;
        r.kind = d.kind;
        r.stage = d.stage;
        r.flags = d.flags;
        r.seatFlags = d.seatFlags;
        r.mode = d.mode;
        r.count = d.count;
        r.detail = Ascii(d.detail, sizeof(d.detail));
        return r;
    }

    Inserted Insert(Db& db, const MatchRow& m)
    {
        uint8_t tr[ADMIN_SEATS];
        for (int t = 0; t < ADMIN_SEATS; ++t) tr[t] = (uint8_t)std::clamp(m.teamRounds[t], 0, 255);
        Stmt st = db.Prepare(
            "INSERT INTO matches (session_id, port, mode, map, started_at, ended_at, end_reason, winner_team, rounds, "
            "team_rounds, atd_on, seats, fingerprint) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT (session_id, port) DO NOTHING RETURNING id");
        st.Bind(1, ToDb(m.sessionId)).Bind(2, m.port).Bind(3, m.mode).Bind(4, m.map).Bind(5, m.startedMs)
            .Bind(6, m.endedMs).Bind(7, m.endReason).Bind(8, m.winnerTeam).Bind(9, m.rounds)
            .BindBlob(10, tr, sizeof(tr)).Bind(11, m.atdOn ? 1 : 0).Bind(12, m.seats);
        if (m.fingerprint.empty()) st.BindNull(13);
        else st.BindBlob(13, m.fingerprint.data(), m.fingerprint.size());
        if (!st.Step())
        {
            // 同じ試合がもうある（送り直し）。足していないので番号も返らない。
            // 指紋が両方にあれば、中身が同じかを見る（どちらかに無ければ、古い送り方なので同じと見る。B2d-1）
            if (m.fingerprint.empty()) return Inserted::Same;
            Stmt old = db.Prepare("SELECT fingerprint FROM matches WHERE session_id = ? AND port = ?");
            old.Bind(1, ToDb(m.sessionId)).Bind(2, m.port);
            if (!old.Step() || old.IsNull(0)) return Inserted::Same;
            return old.Blob(0) == m.fingerprint ? Inserted::Same : Inserted::Different;
        }
        const int64_t id = st.Int64(0);

        std::string sql = std::string("INSERT INTO match_players (match_id, ") + PLAYER_COLS + ") VALUES (?";
        for (int i = 0; i < PLAYER_COL_COUNT; ++i) sql += ", ?";
        sql += ")";
        Stmt sp = db.Prepare(sql.c_str());
        for (const PlayerRow& p : m.players)
        {
            const std::vector<uint8_t> rw = PackRewind(p.rewind);
            const std::vector<uint8_t> dc = PackDetect(p);
            sp.Bind(1, id).Bind(2, p.seat).Bind(3, p.team).Bind(4, p.flags).Bind(5, p.outcome)
                .Bind(6, p.kills).Bind(7, p.deaths).Bind(8, p.drops).Bind(9, p.reconnects).Bind(10, p.migrations)
                .Bind(11, p.stallMaxMs).Bind(12, p.rttAvgMs).Bind(13, p.rttMaxMs).Bind(14, p.upLossPct)
                .Bind(15, p.downLossPct).Bind(16, p.jitterMs).Bind(17, p.fpsAvg).Bind(18, p.fpsMin)
                .Bind(19, p.statSeconds).Bind(20, p.downAvgMs).Bind(21, p.atdAvgMs).Bind(22, p.engagedTicks)
                .Bind(23, p.shots).Bind(24, p.declared).Bind(25, p.clamped).Bind(26, p.viewDiff).Bind(27, p.viewAbs)
                .BindBlob(28, rw.data(), rw.size()).Bind(29, p.guesses).Bind(30, p.holds).Bind(31, p.judged)
                .Bind(32, p.moveMiss).Bind(33, p.fireMiss).Bind(34, p.aimMiss).Bind(35, p.aimErrDeg)
                .Bind(37, p.speedMax).Bind(38, p.oldViewMax).Bind(39, p.detectLine);
            if (p.detected) sp.BindBlob(36, dc.data(), dc.size());
            else sp.BindNull(36);   // 数えていない
            // 成績（表の版9）。版5までのゲームサーバーの試合は NULL、最後までいた人の gone_* も NULL
            if (p.hasResult)
                sp.Bind(40, p.damage).Bind(41, p.hits).Bind(42, p.headHits).Bind(43, p.fired).Bind(44, p.assists)
                .Bind(45, p.firstKills).Bind(46, p.roundsIn).Bind(47, p.roundsSurvived);
            else
                for (int k = 40; k <= 47; ++k) sp.BindNull(k);
            if (p.hasResult && p.goneRound >= 0) sp.Bind(48, p.goneLead).Bind(49, p.goneRound);
            else sp.BindNull(48).BindNull(49);
            sp.Run();
            sp.Reset();
        }

        Stmt pp = db.Prepare(
            "INSERT INTO match_atd_pairs (match_id, a, b, ticks, raw_diff_ms, eff_diff_ms) VALUES (?, ?, ?, ?, ?, ?)");
        for (const PairRow& r : m.pairs)
        {
            pp.Bind(1, id).Bind(2, r.a).Bind(3, r.b).Bind(4, r.ticks).Bind(5, r.rawDiffMs).Bind(6, r.effDiffMs);
            pp.Run();
            pp.Reset();
        }
        return Inserted::New;
    }

    void InsertConn(Db& db, const ConnRow& c)
    {
        db.Prepare("INSERT INTO conn_events (ts, port, session_id, seat, kind, flags, value_ms) VALUES (?, ?, ?, ?, ?, ?, ?)")
            .Bind(1, c.ts).Bind(2, c.port).Bind(3, ToDb(c.sessionId)).Bind(4, c.seat).Bind(5, c.kind).Bind(6, c.flags)
            .Bind(7, c.valueMs).Run();
    }

    void InsertDetection(Db& db, const DetectRow& d)
    {
        db.Prepare("INSERT INTO detections (ts, port, session_id, seat, kind, stage, flags, seat_flags, mode, count, detail) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)")
            .Bind(1, d.ts).Bind(2, d.port).Bind(3, ToDb(d.sessionId)).Bind(4, d.seat).Bind(5, d.kind).Bind(6, d.stage)
            .Bind(7, d.flags).Bind(8, d.seatFlags).Bind(9, d.mode).Bind(10, d.count).Bind(11, d.detail).Run();
    }

    void Purge(Db& db, int64_t before)
    {
        // 人と組は ON DELETE CASCADE で一緒に消える。アカウントのいる試合（戦績、B-4b）と、リプレイを置いている試合は残す（R2）
        db.Prepare("DELETE FROM matches m WHERE m.ended_at < ? "
            "AND NOT EXISTS (SELECT 1 FROM lineup_seats l WHERE l.session_id = m.session_id AND l.port = m.port AND l.account_id IS NOT NULL) "
            "AND NOT EXISTS (SELECT 1 FROM replays r WHERE r.match_id = m.id AND r.deleted_at IS NULL)").Bind(1, before).Run();
        // つながりの出来事と検知は、残した試合の分も残す
        db.Prepare("DELETE FROM conn_events c WHERE c.ts < ? "
            "AND NOT EXISTS (SELECT 1 FROM matches m WHERE m.session_id = c.session_id AND m.port = c.port)").Bind(1, before).Run();
        db.Prepare("DELETE FROM detections d WHERE d.ts < ? "
            "AND NOT EXISTS (SELECT 1 FROM matches m WHERE m.session_id = d.session_id AND m.port = d.port)").Bind(1, before).Run();
    }

    std::vector<MatchRow> List(Db& db, int64_t sinceMs, int limit)
    {
        std::vector<MatchRow> out;
        {
            const std::string sql = std::string("SELECT ") + MATCH_COLS +
                " FROM matches WHERE ended_at >= ? ORDER BY ended_at DESC, id DESC LIMIT ?";
            Stmt st = db.Prepare(sql.c_str());
            st.Bind(1, sinceMs).Bind(2, limit);
            while (st.Step()) out.push_back(ReadMatch(st));
        }
        for (MatchRow& m : out) LoadPlayers(db, m);
        return out;
    }

    bool Load(Db& db, int64_t id, MatchRow& out)
    {
        {
            const std::string sql = std::string("SELECT ") + MATCH_COLS + " FROM matches WHERE id = ?";
            Stmt st = db.Prepare(sql.c_str());
            st.Bind(1, id);
            if (!st.Step()) return false;
            out = ReadMatch(st);
        }
        LoadPlayers(db, out);
        Stmt pp = db.Prepare(
            "SELECT a, b, ticks, raw_diff_ms, eff_diff_ms FROM match_atd_pairs WHERE match_id = ? ORDER BY a, b");
        pp.Bind(1, id);
        while (pp.Step())
        {
            PairRow r;
            r.a = (int)pp.Int64(0);
            r.b = (int)pp.Int64(1);
            r.ticks = pp.Int64(2);
            r.rawDiffMs = pp.Double(3);
            r.effDiffMs = pp.Double(4);
            out.pairs.push_back(r);
        }
        return true;
    }

    namespace
    {
        ConnRow ReadConn(const Stmt& st)
        {
            ConnRow c;
            c.ts = st.Int64(0);
            c.port = (int)st.Int64(1);
            c.sessionId = FromDb(st.Int64(2));
            c.seat = (int)st.Int64(3);
            c.kind = (int)st.Int64(4);
            c.flags = (int)st.Int64(5);
            c.valueMs = st.Int64(6);
            return c;
        }
    }

    std::vector<ConnRow> LoadConns(Db& db, int64_t sinceMs, int limit)
    {
        std::vector<ConnRow> out;
        Stmt st = db.Prepare(
            "SELECT ts, port, session_id, seat, kind, flags, value_ms FROM conn_events WHERE ts >= ? "
            "ORDER BY ts DESC, id DESC LIMIT ?");
        st.Bind(1, sinceMs).Bind(2, limit);
        while (st.Step()) out.push_back(ReadConn(st));
        return out;
    }

    std::vector<ConnRow> LoadConnsOf(Db& db, uint64_t sessionId, int port)
    {
        std::vector<ConnRow> out;
        Stmt st = db.Prepare(
            "SELECT ts, port, session_id, seat, kind, flags, value_ms FROM conn_events WHERE session_id = ? AND port = ? "
            "ORDER BY ts, id");
        st.Bind(1, ToDb(sessionId)).Bind(2, port);
        while (st.Step()) out.push_back(ReadConn(st));
        return out;
    }

    Fairness LoadFairness(Db& db, int64_t sinceMs)
    {
        Fairness f;
        {
            Stmt st = db.Prepare("SELECT count(*) FROM matches WHERE ended_at >= ?");
            st.Bind(1, sinceMs);
            if (st.Step()) f.matches = (int)st.Int64(0);
        }
        {
            // 組：交戦した tick の重み付きで、ATD の前と後の差を平均する
            Stmt st = db.Prepare(
                "SELECT m.atd_on, a.ticks, a.raw_diff_ms, a.eff_diff_ms FROM match_atd_pairs a "
                "JOIN matches m ON m.id = a.match_id WHERE m.ended_at >= ?");
            st.Bind(1, sinceMs);
            double rawOn = 0, effOn = 0, rawOff = 0, effOff = 0;
            while (st.Step())
            {
                const int64_t n = st.Int64(1);
                Fairness::Atd& g = st.Int64(0) != 0 ? f.atdOn : f.atdOff;
                double& raw = st.Int64(0) != 0 ? rawOn : rawOff;
                double& eff = st.Int64(0) != 0 ? effOn : effOff;
                g.ticks += n;
                raw += st.Double(2) * (double)n;
                eff += st.Double(3) * (double)n;
            }
            if (f.atdOn.ticks > 0) { f.atdOn.rawDiffMs = rawOn / f.atdOn.ticks; f.atdOn.effDiffMs = effOn / f.atdOn.ticks; }
            if (f.atdOff.ticks > 0) { f.atdOff.rawDiffMs = rawOff / f.atdOff.ticks; f.atdOff.effDiffMs = effOff / f.atdOff.ticks; }
        }
        {
            Stmt st = db.Prepare(
                "SELECT p.flags, p.shots, p.declared, p.clamped, p.view_diff, p.view_abs, p.rewind, "
                "p.guesses, p.holds, p.judged, p.move_miss, p.fire_miss, p.aim_miss, p.aim_err_deg, "
                "p.rtt_avg_ms, p.up_loss_pct, p.down_loss_pct, p.jitter_ms, p.stat_seconds "
                "FROM match_players p JOIN matches m ON m.id = p.match_id WHERE m.ended_at >= ?");
            st.Bind(1, sinceMs);
            double diffH = 0, absH = 0, diffB = 0, absB = 0, aimErr = 0;
            int statPlayers = 0;
            while (st.Step())
            {
                const bool bot = (st.Int64(0) & SEAT_BOT) != 0;
                Fairness::View& v = bot ? f.bots : f.humans;
                double& diff = bot ? diffB : diffH;
                double& absSum = bot ? absB : absH;
                const int64_t declared = st.Int64(2);
                ++v.players;
                v.shots += st.Int64(1);
                v.declared += declared;
                v.clamped += st.Int64(3);
                diff += st.Double(4) * (double)declared;
                absSum += st.Double(5) * (double)declared;
                const auto rw = UnpackRewind(st.Blob(6));
                for (int b = 0; b < ADMIN_REWIND_BUCKETS; ++b) v.rewind[b] += rw[b];

                const int64_t judged = st.Int64(9);
                f.guesses += st.Int64(7);
                f.holds += st.Int64(8);
                f.judged += judged;
                f.moveMiss += st.Int64(10);
                f.fireMiss += st.Int64(11);
                f.aimMiss += st.Int64(12);
                aimErr += st.Double(13) * (double)judged;

                if (!bot)
                {
                    ++f.netPlayers;
                    f.rttAvgMs += st.Double(14);
                    f.upLossPct += st.Double(15);
                    if (st.Int64(18) > 0)
                    {
                        ++statPlayers;
                        f.downLossPct += st.Double(16);
                        f.jitterMs += st.Double(17);
                    }
                }
            }
            if (f.humans.declared > 0) { f.humans.diffAvg = diffH / f.humans.declared; f.humans.absAvg = absH / f.humans.declared; }
            if (f.bots.declared > 0) { f.bots.diffAvg = diffB / f.bots.declared; f.bots.absAvg = absB / f.bots.declared; }
            if (f.judged > 0) f.aimErrDeg = aimErr / f.judged;
            if (f.netPlayers > 0) { f.rttAvgMs /= f.netPlayers; f.upLossPct /= f.netPlayers; }
            if (statPlayers > 0) { f.downLossPct /= statPlayers; f.jitterMs /= statPlayers; }
        }
        return f;
    }

    ConnStats LoadConnStats(Db& db, int64_t sinceMs)
    {
        ConnStats c;
        std::vector<int64_t> backs, stalls;
        {
            Stmt st = db.Prepare("SELECT kind, flags, value_ms FROM conn_events WHERE ts >= ?");
            st.Bind(1, sinceMs);
            while (st.Step())
            {
                const int kind = (int)st.Int64(0);
                const int flags = (int)st.Int64(1);
                const int64_t v = st.Int64(2);
                switch (kind)
                {
                case CONN_DROP:
                    ++c.drops;
                    if (flags & CONN_PAUSED) ++c.dropsPaused;
                    break;
                case CONN_BACK:
                    ++c.backs;
                    backs.push_back(v);
                    break;
                case CONN_OUT:
                    ++c.outs;
                    break;
                case CONN_MIGRATE:
                    ++c.migrations;
                    if (flags & CONN_IP_CHANGED) ++c.ipChanged;
                    stalls.push_back(v);
                    break;
                default:
                    break;
                }
            }
        }
        c.backP50Ms = Percentile(backs, 0.5);
        c.backMaxMs = backs.empty() ? 0 : *std::max_element(backs.begin(), backs.end());
        c.stallP50Ms = Percentile(stalls, 0.5);
        c.stallMaxMs = stalls.empty() ? 0 : *std::max_element(stalls.begin(), stalls.end());
        {
            Stmt st = db.Prepare(
                "SELECT p.flags FROM match_players p JOIN matches m ON m.id = p.match_id WHERE m.ended_at >= ?");
            st.Bind(1, sinceMs);
            while (st.Step())
            {
                ++c.seats;
                if (st.Int64(0) & SEAT_RELAY) ++c.relaySeats;
            }
        }
        return c;
    }

    // ---- 検知（M4b）----

    namespace
    {
        /// @brief 検知を読む SELECT（終わった試合の番号を後ろに付ける）
        const char* const DETECT_SELECT =
            "SELECT d.ts, d.port, d.session_id, d.seat, d.kind, d.stage, d.flags, d.seat_flags, d.mode, d.count, d.detail, "
            "coalesce(m.id, 0) FROM detections d LEFT JOIN matches m ON m.session_id = d.session_id AND m.port = d.port ";

        DetectRow ReadDetect(const Stmt& st)
        {
            DetectRow r;
            r.ts = st.Int64(0);
            r.port = (int)st.Int64(1);
            r.sessionId = FromDb(st.Int64(2));
            r.seat = (int)st.Int64(3);
            r.kind = (int)st.Int64(4);
            r.stage = (int)st.Int64(5);
            r.flags = (int)st.Int64(6);
            r.seatFlags = (int)st.Int64(7);
            r.mode = (int)st.Int64(8);
            r.count = st.Int64(9);
            r.detail = st.Text(10);
            r.matchId = st.Int64(11);
            return r;
        }
    }

    std::vector<DetectRow> LoadDetections(Db& db, int64_t sinceMs, int limit)
    {
        std::vector<DetectRow> out;
        const std::string sql = std::string(DETECT_SELECT) + "WHERE d.ts >= ? ORDER BY d.ts DESC, d.id DESC LIMIT ?";
        Stmt st = db.Prepare(sql.c_str());
        st.Bind(1, sinceMs).Bind(2, limit);
        while (st.Step()) out.push_back(ReadDetect(st));
        return out;
    }

    std::vector<DetectRow> LoadDetectionsOf(Db& db, uint64_t sessionId, int seat)
    {
        std::vector<DetectRow> out;
        const std::string sql = std::string(DETECT_SELECT) + "WHERE d.session_id = ? AND d.seat = ? ORDER BY d.ts, d.id";
        Stmt st = db.Prepare(sql.c_str());
        st.Bind(1, ToDb(sessionId)).Bind(2, seat);
        while (st.Step()) out.push_back(ReadDetect(st));
        return out;
    }

    bool LoadPlayerOf(Db& db, uint64_t sessionId, int seat, int64_t& matchId, PlayerRow& out)
    {
        const std::string sql = std::string("SELECT match_id, ") + PLAYER_COLS +
            " FROM match_players WHERE seat = ? AND match_id = "
            "(SELECT id FROM matches WHERE session_id = ? ORDER BY ended_at DESC LIMIT 1)";
        Stmt st = db.Prepare(sql.c_str());
        st.Bind(1, seat).Bind(2, ToDb(sessionId));
        if (!st.Step()) return false;
        matchId = st.Int64(0);
        out = ReadPlayer(st, 1);
        return true;
    }

    DetectStats LoadDetectStats(Db& db, int64_t sinceMs)
    {
        DetectStats s;
        {
            Stmt st = db.Prepare("SELECT count(*) FROM matches WHERE ended_at >= ?");
            st.Bind(1, sinceMs);
            if (st.Step()) s.matches = (int)st.Int64(0);
        }
        // 数えていない席は detect_counts が NULL なので入れない
        Stmt st = db.Prepare(
            "SELECT p.flags, p.detect_counts, p.speed_max, p.old_view_max, p.detect_line FROM match_players p "
            "JOIN matches m ON m.id = p.match_id WHERE m.ended_at >= ? AND p.detect_counts IS NOT NULL");
        st.Bind(1, sinceMs);
        while (st.Step())
        {
            DetectStats::Side& side = (st.Int64(0) & SEAT_BOT) ? s.bots : s.humans;
            PlayerRow p;
            UnpackDetect(st.Blob(1), p);
            ++side.seats;
            for (int k = 0; k < ADMIN_DETECT_KINDS; ++k)
            {
                side.counts[k] += p.detect[k];
                if (p.detect[k] > 0) ++side.seatsWith[k];
            }
            side.speedMax = std::max(side.speedMax, st.Double(2));
            side.oldViewMax = std::max(side.oldViewMax, (int)st.Int64(3));
            const int line = (int)st.Int64(4);
            if (line >= 1 && line <= ADMIN_DETECT_KINDS) ++side.lines[line - 1];
        }
        return s;
    }

    // ---- 通信量（A1）----

    TrafficRow FromTraffic(uint16_t port, const AdminSeatTraffic& t)
    {
        TrafficRow r;
        r.sessionId = t.sessionId;
        r.port = port;
        r.seat = t.seat;
        r.udpInCount = t.udpInDatagrams;
        r.udpInBytes = t.udpInBytes;
        for (int k = 0; k < ADMIN_TRAFFIC_KINDS; ++k)
        {
            r.up[k] = t.up[k];
            r.down[k] = t.down[k];
        }
        return r;
    }

    void InsertTraffic(Db& db, const TrafficRow& t)
    {
        Stmt find = db.Prepare("SELECT id FROM matches WHERE session_id = ? AND port = ?");
        find.Bind(1, ToDb(t.sessionId)).Bind(2, t.port);
        if (!find.Step()) return;   // 要約が届いていない試合（普通は無い）
        const int64_t matchId = find.Int64(0);
        const std::vector<uint8_t> up = PackCells(t.up), down = PackCells(t.down);
        db.Prepare(
            "INSERT INTO match_traffic (match_id, seat, udp_in_count, udp_in_bytes, up, down) VALUES (?, ?, ?, ?, ?, ?) "
            "ON CONFLICT (match_id, seat) DO NOTHING")
            .Bind(1, matchId).Bind(2, t.seat).Bind(3, t.udpInCount).Bind(4, t.udpInBytes)
            .BindBlob(5, up.data(), up.size()).BindBlob(6, down.data(), down.size()).Run();
    }

    std::vector<TrafficRow> LoadTrafficOf(Db& db, int64_t matchId)
    {
        std::vector<TrafficRow> out;
        Stmt st = db.Prepare("SELECT seat, udp_in_count, udp_in_bytes, up, down FROM match_traffic WHERE match_id = ? ORDER BY seat");
        st.Bind(1, matchId);
        while (st.Step())
        {
            TrafficRow t;
            t.seat = (int)st.Int64(0);
            t.udpInCount = st.Int64(1);
            t.udpInBytes = st.Int64(2);
            t.up = UnpackCells(st.Blob(3));
            t.down = UnpackCells(st.Blob(4));
            out.push_back(t);
        }
        return out;
    }

    TrafficLayers Layers(int kind, const AdminTrafficCell& c)
    {
        TrafficLayers l;
        l.count = c.count;
        l.plain = c.bytes;
        const bool sealed = kind != TRAFFIC_HANDSHAKE && kind != TRAFFIC_MIGRATE;   // 握手と引っ越しは暗号化しない
        const bool enet = kind != TRAFFIC_MIGRATE;                                   // 引っ越しは ENet を通らない UDP
        l.sealed = l.plain + (sealed ? TRAFFIC_SEAL_BYTES * l.count : 0);
        l.enet = l.sealed + (enet ? TRAFFIC_ENET_BYTES * l.count : 0);
        l.wire = l.enet + TRAFFIC_IPUDP_BYTES * l.count;
        return l;
    }

    TrafficStats LoadTrafficStats(Db& db, int64_t sinceMs)
    {
        TrafficStats s;
        Stmt st = db.Prepare(
            "SELECT m.id, m.mode, m.ended_at - m.started_at, t.up, t.down FROM match_traffic t "
            "JOIN matches m ON m.id = t.match_id WHERE m.ended_at >= ? AND m.end_reason != ? ORDER BY m.id");
        // 結果なしで閉じた試合は入れない（全員いなくなってから 3分待った時間も長さに入り、1人あたりが低く出る）
        st.Bind(1, sinceMs).Bind(2, (int)END_CLOSED);
        int64_t lastMatch = 0;
        while (st.Step())
        {
            const int mode = (int)st.Int64(1);
            if (mode < 0 || mode >= (int)s.modes.size()) continue;
            TrafficStats::Mode& md = s.modes[mode];
            if (st.Int64(0) != lastMatch) { lastMatch = st.Int64(0); ++md.matches; }
            ++md.seats;
            md.seatSeconds += std::max<int64_t>(st.Int64(2), 0) / 1000.0;
            const TrafficCells up = UnpackCells(st.Blob(3)), down = UnpackCells(st.Blob(4));
            for (int k = 0; k < ADMIN_TRAFFIC_KINDS; ++k)
            {
                md.upWire += Layers(k, up[k]).wire;
                md.downWire += Layers(k, down[k]).wire;
            }
        }
        return s;
    }
}