/**
 * @file LineupDb.cpp
 * @brief 組んだ試合（B2c）。
 */
#include "LineupDb.h"
#include <cstring>

namespace LineupDb
{
    Crypto::Bytes Fingerprint(const AdminMatchCreated& m)
    {
        // 決まった順番に並べる。送るたびに変わる値（時刻）は入れない（正しい送り直しを「中身が違う」と断らないため）
        std::string s;
        auto put = [&s](const void* p, size_t n) { s.append((const char*)p, n); };
        put(&m.sessionId, sizeof(m.sessionId));
        put(&m.port, sizeof(m.port));
        put(&m.mode, sizeof(m.mode));
        put(&m.seats, sizeof(m.seats));
        for (int i = 0; i < m.seats && i < ADMIN_SEATS; ++i)
        {
            put(&m.seat[i].accountId, sizeof(m.seat[i].accountId));
            put(&m.seat[i].team, sizeof(m.seat[i].team));
            put(&m.seat[i].flags, sizeof(m.seat[i].flags));
        }
        return Crypto::Sha256(s);
    }

    Recorded Record(Db& db, const AdminMatchCreated& m, int64_t now)
    {
        const Crypto::Bytes hash = Fingerprint(m);
        Transaction tx(db);
        db.Prepare("INSERT INTO lineups (session_id, port, mode, season_id, created_at, status, created_hash) "
            "VALUES (?, ?, ?, (SELECT id FROM seasons WHERE ended_at IS NULL ORDER BY id DESC LIMIT 1), ?, ?, ?) "
            "ON CONFLICT (session_id, port) DO NOTHING")
            .Bind(1, (int64_t)m.sessionId).Bind(2, (int64_t)m.port).Bind(3, (int64_t)m.mode)
            .Bind(4, m.createdMs > 0 ? m.createdMs : now).Bind(5, STATUS_OPEN).BindBlob(6, hash.data(), hash.size()).Run();
        if (db.Changes() == 0)
        {
            // もうある。中身の指紋で、同じ知らせの送り直しか、別の中身かを見分ける（何も書かない）
            Stmt old = db.Prepare("SELECT created_hash FROM lineups WHERE session_id = ? AND port = ?");
            old.Bind(1, (int64_t)m.sessionId).Bind(2, (int64_t)m.port);
            const bool same = old.Step() && Crypto::SameBytes(old.Blob(0), hash);
            return same ? Recorded::Same : Recorded::Different;
        }
        for (int i = 0; i < m.seats && i < ADMIN_SEATS; ++i)
        {
            const AdminLineupSeat& s = m.seat[i];
            // アカウントは、DB にあるときだけ入れる（無ければ NULL＝ゲスト。参照の誤りで書けずに送り直しが続かないように）
            db.Prepare("INSERT INTO lineup_seats (session_id, port, seat, account_id, team, is_test) "
                "VALUES (?, ?, ?, (SELECT id FROM accounts WHERE id = ?), ?, ?)")
                .Bind(1, (int64_t)m.sessionId).Bind(2, (int64_t)m.port).Bind(3, i).Bind(4, s.accountId)
                .Bind(5, (int64_t)s.team).Bind(6, (s.flags & LINEUP_TEST) ? 1 : 0).Run();
        }
        tx.Commit();
        return Recorded::New;
    }

    void Close(Db& db, const AdminMatchClosed& m)
    {
        db.Prepare("UPDATE lineups SET status = ?, closed_at = ? WHERE session_id = ? AND port = ? AND status = ?")
            .Bind(1, m.how == 0 ? STATUS_FINISHED : STATUS_EXPIRED).Bind(2, m.closedMs)
            .Bind(3, (int64_t)m.sessionId).Bind(4, (int64_t)m.port).Bind(5, STATUS_OPEN).Run();
    }

    bool InMatch(Db& db, int64_t accountId, int64_t now)
    {
        Stmt st = db.Prepare(
            "SELECT 1 FROM lineup_seats s JOIN lineups l ON l.session_id = s.session_id AND l.port = s.port "
            "WHERE s.account_id = ? AND l.status = ? AND l.created_at > ? LIMIT 1");
        st.Bind(1, accountId).Bind(2, STATUS_OPEN).Bind(3, now - IN_MATCH_MS);
        return st.Step();
    }
}
