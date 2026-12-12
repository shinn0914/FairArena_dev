#include "ReplayDb.h"
#include "Net/ReplayFile.h"
#include "Crypto.h"
#include <filesystem>
#include <fstream>
#include <iterator>

namespace ReplayDb
{
    namespace
    {
        /// @brief まだ置いてある1つ（消す候補）
        struct Live
        {
            int64_t matchId = 0;
            std::string file;
            int64_t bytes = 0;
        };

        std::vector<Live> Select(Db& db, const char* sql, int64_t arg, bool bind)
        {
            std::vector<Live> out;
            Stmt st = db.Prepare(sql);
            if (bind) st.Bind(1, arg);
            while (st.Step()) out.push_back(Live{ st.Int64(0), st.Text(1), st.Int64(2) });
            return out;
        }
    }

    ReplayRow FromSummary(const MatchDb::MatchRow& m, uint32_t bytes, const uint8_t* sha256)
    {
        ReplayRow r;
        r.file = Replay::FileName(m.sessionId, (uint16_t)m.port);
        r.bytes = bytes;
        r.sha256.assign(sha256, sha256 + 32);
        r.createdAt = m.endedMs;
        // 全員がボットなら1日。検知で線を越えた人がいれば、確かめ待ちにして90日（S3 にも送る）
        bool allBots = !m.players.empty();
        for (const MatchDb::PlayerRow& p : m.players)
        {
            if ((p.flags & SEAT_BOT) == 0) allBots = false;
            if (p.detectLine != 0) r.hold = true;
        }
        r.keepUntil = m.endedMs + (r.hold ? KEEP_HOLD_MS : allBots ? KEEP_BOT_MS : KEEP_HUMAN_MS);
        r.s3 = r.hold ? S3_PENDING : S3_NONE;
        return r;
    }

    bool Insert(Db& db, const ReplayRow& r, uint64_t sessionId, int port)
    {
        Stmt id = db.Prepare("SELECT id FROM matches WHERE session_id = ? AND port = ?");
        id.Bind(1, MatchDb::ToDb(sessionId)).Bind(2, port);
        if (!id.Step()) return false;
        const int64_t matchId = id.Int64(0);
        Stmt st = db.Prepare("INSERT INTO replays (match_id, file, bytes, sha256, created_at, keep_until, hold, s3) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT (match_id) DO NOTHING RETURNING match_id");
        st.Bind(1, matchId).Bind(2, r.file).Bind(3, r.bytes).BindBlob(4, r.sha256.data(), r.sha256.size())
            .Bind(5, r.createdAt).Bind(6, r.keepUntil).Bind(7, r.hold ? 1 : 0).Bind(8, r.s3);
        return st.Step();
    }

    bool Load(Db& db, int64_t matchId, ReplayRow& out)
    {
        Stmt st = db.Prepare("SELECT match_id, file, bytes, sha256, created_at, keep_until, hold, s3, deleted_at, deleted_why "
            "FROM replays WHERE match_id = ?");
        st.Bind(1, matchId);
        if (!st.Step()) return false;
        out.matchId = st.Int64(0);
        out.file = st.Text(1);
        out.bytes = st.Int64(2);
        out.sha256 = st.Blob(3);
        out.createdAt = st.Int64(4);
        out.keepUntil = st.Int64(5);
        out.hold = st.Int64(6) != 0;
        out.s3 = (int)st.Int64(7);
        out.deletedAt = st.IsNull(8) ? 0 : st.Int64(8);
        out.deletedWhy = st.IsNull(9) ? 0 : (int)st.Int64(9);
        return true;
    }

    FileCheck ReadFile(const std::string& dir, const ReplayRow& r, std::string& out)
    {
        out.clear();
        if (dir.empty() || r.deletedAt != 0) return FileCheck::Gone;
        std::ifstream in(std::filesystem::path(dir) / r.file, std::ios::binary);
        if (!in) return FileCheck::Gone;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if ((int64_t)out.size() != r.bytes || Crypto::Sha256(out) != r.sha256) return FileCheck::Corrupt;
        return FileCheck::Ok;
    }

    Swept Clean(Db& db, int64_t now, uint64_t freeBytes, const std::function<bool(const std::string&)>& remove)
    {
        Swept s;
        // 1つ消して、行に消した時刻と理由を書く。ファイルがもう無ければ「無かった」にする
        auto drop = [&](const Live& l, int why, int& counter) {
            if (remove(l.file))
            {
                s.freedBytes += l.bytes;
                ++counter;
            }
            else
            {
                why = WHY_MISSING;
                ++s.missing;
            }
            db.Prepare("UPDATE replays SET deleted_at = ?, deleted_why = ? WHERE match_id = ?")
                .Bind(1, now).Bind(2, why).Bind(3, l.matchId).Run();
            };

        // 1) 期限が過ぎた物（確かめ待ちも、90日を過ぎたら消す）
        for (const Live& l : Select(db, "SELECT match_id, file, bytes FROM replays WHERE deleted_at IS NULL AND keep_until <= ? "
            "ORDER BY keep_until, match_id", now, true))
            drop(l, WHY_EXPIRED, s.expired);

        // 2) 合計の上限と 3) ディスクの空き。確かめ待ちでない古い物から消す（確かめ待ちは上限を超えても残す）
        Stmt total = db.Prepare("SELECT COALESCE(SUM(bytes), 0) FROM replays WHERE deleted_at IS NULL");
        int64_t live = total.Step() ? total.Int64(0) : 0;
        const std::vector<Live> old = Select(db, "SELECT match_id, file, bytes FROM replays WHERE deleted_at IS NULL AND hold = 0 "
            "ORDER BY created_at, match_id", 0, false);
        for (const Live& l : old)
        {
            const bool overCap = live > CAP_BYTES;
            // 足し算はあふれる（空きが分からないときは ~0 が来る）ので、引き算で比べる
            const bool lowDisk = freeBytes < Replay::MIN_FREE_BYTES && (uint64_t)s.freedBytes < Replay::MIN_FREE_BYTES - freeBytes;
            if (!overCap && !lowDisk) break;
            drop(l, overCap ? WHY_CAP : WHY_DISK, overCap ? s.capped : s.disk);
            live -= l.bytes;
        }
        return s;
    }
}