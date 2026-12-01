/**
 * @file PlayerAuth.cpp
 * @brief プレイヤーのアカウント（B2a）。
 */
#include "PlayerAuth.h"
#include "Net/JoinTicket.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace
{
    std::atomic<bool> g_fastHash{ false };

    /// @brief 復旧コードに使う字（I・O・0・1 を除いた32字。256 を割り切るので、乱数のバイトから偏りなく選べる）
    const char RECOVERY_ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    constexpr size_t RECOVERY_LENGTH = 16;

    /// @brief 名前が無いときも同じだけ時間をかけるための、照合用のハッシュ（中身は誰も知らない）
    const std::string& DummyHash()
    {
        static std::once_flag once;
        static std::string h;
        std::call_once(once, [] { Crypto::PasswordHash(Crypto::ToHex(Crypto::RandomBytes(16)), h, g_fastHash); });
        return h;
    }

    struct Account
    {
        int64_t id = 0;
        std::string displayName;
        std::string passwordHash;
        Crypto::Bytes recoveryHash;
    };

    /// @brief ログイン ID から、削除していないアカウント（大文字と小文字は区別しない）
    std::optional<Account> FindByLoginId(Db& db, const std::string& loginId)
    {
        Stmt st = db.Prepare("SELECT id, display_name, password_hash, recovery_hash FROM accounts WHERE login_id = ? AND deleted_at IS NULL");
        st.Bind(1, loginId);
        if (!st.Step()) return std::nullopt;
        Account a;
        a.id = st.Int64(0);
        a.displayName = st.Text(1);
        a.passwordHash = st.Text(2);
        a.recoveryHash = st.Blob(3);
        return a;
    }

    /// @brief 止められていれば、解けるまでのミリ秒。止められていなければ 0
    int64_t LockedFor(Db& db, int64_t accountId, const std::string& ip, int64_t now)
    {
        Stmt st = db.Prepare("SELECT locked_until FROM account_login_failures WHERE account_id = ? AND ip = ?");
        st.Bind(1, accountId).Bind(2, ip);
        if (st.Step() && st.Int64(0) > now) return st.Int64(0) - now;
        return 0;
    }

    /// @brief 失敗を1つ数え、LOCK_FAILS 回目なら止める（DB 係の中で呼ぶ）。期限の過ぎた止めは消してから数え直す
    void CountFailure(Db& db, int64_t accountId, const std::string& ip, int64_t now)
    {
        db.Prepare("DELETE FROM account_login_failures WHERE locked_until > 0 AND locked_until <= ?").Bind(1, now).Run();
        db.Prepare(
            "INSERT INTO account_login_failures (account_id, ip, failed_count, locked_until) VALUES (?, ?, 1, 0) "
            "ON CONFLICT (account_id, ip) DO UPDATE SET failed_count = account_login_failures.failed_count + 1, "
            "locked_until = CASE WHEN account_login_failures.failed_count + 1 >= ? THEN ? ELSE account_login_failures.locked_until END")
            .Bind(1, accountId).Bind(2, ip).Bind(3, PlayerAuth::LOCK_FAILS).Bind(4, now + PlayerAuth::LOCK_MS).Run();
    }

    /// @brief 失敗を数えて Failed を返す
    PlayerAuth::Result Fail(DbWorker& worker, int64_t accountId, const std::string& ip, int64_t now)
    {
        worker.Run([&](Db& db) { CountFailure(db, accountId, ip, now); }).get();
        return PlayerAuth::Result{};
    }

    PlayerAuth::Result Make(PlayerAuth::Status s, int64_t retryAfterMs = 0)
    {
        PlayerAuth::Result r;
        r.status = s;
        r.retryAfterMs = retryAfterMs;
        return r;
    }
}

namespace PlayerAuth
{
    bool ValidName(const std::string& s)
    {
        if (s.size() < 3 || s.size() > 16) return false;
        for (char c : s)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
        return true;
    }

    bool ValidPassword(const std::string& s)
    {
        if (s.size() < 8 || s.size() > 64) return false;
        for (char c : s)
            if (c < 0x21 || c > 0x7E) return false;
        return true;
    }

    std::string NewRecoveryCode()
    {
        const Crypto::Bytes b = Crypto::RandomBytes(RECOVERY_LENGTH);
        std::string out;
        for (size_t i = 0; i < RECOVERY_LENGTH; ++i)
        {
            if (i > 0 && i % 4 == 0) out += '-';
            out += RECOVERY_ALPHABET[b[i] & 31];
        }
        return out;
    }

    std::string NormalizeRecoveryCode(const std::string& s)
    {
        std::string out;
        for (char c : s)
        {
            if (c == '-' || c == ' ') continue;
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if (std::find(std::begin(RECOVERY_ALPHABET), std::end(RECOVERY_ALPHABET) - 1, c) == std::end(RECOVERY_ALPHABET) - 1)
                return std::string();
            out += c;
        }
        return out.size() == RECOVERY_LENGTH ? out : std::string();
    }

    Tier TierOf(double v)
    {
        static const char* const NAMES[6] = { "bronze", "silver", "gold", "platinum", "diamond", "master" };
        int idx = 0;
        if (v >= 4.0) idx = std::min(17, (int)std::floor((v - 4.0) / 2.0) + 1);   // 4 未満がブロンズ1、そこから2ずつ
        Tier t;
        t.index = idx;
        t.name = NAMES[idx / 3];
        t.division = idx % 3 + 1;
        return t;
    }

    Result Register(DbWorker& worker, DbReader& reader, const std::string& loginId, const std::string& password,
        const std::string& displayName, int64_t now)
    {
        if (!ValidName(loginId)) return Make(Status::InvalidLoginId);
        if (!ValidName(displayName)) return Make(Status::InvalidDisplayName);
        if (!ValidPassword(password)) return Make(Status::InvalidPassword);

        // 使われている名前なら、重いハッシュを計算する前に断る（最後は DB 係の中でもう一度確かめる）
        {
            Db& rd = reader.Get();
            Stmt a = rd.Prepare("SELECT 1 FROM accounts WHERE login_id = ?");
            a.Bind(1, loginId);
            if (a.Step()) return Make(Status::LoginIdTaken);
            Stmt b = rd.Prepare("SELECT 1 FROM accounts WHERE display_name = ?");
            b.Bind(1, displayName);
            if (b.Step()) return Make(Status::DisplayNameTaken);
        }

        std::string hash;
        if (Crypto::PasswordHash(password, hash, g_fastHash) != Crypto::PwResult::Ok) return Make(Status::Busy);
        const std::string code = NewRecoveryCode();
        const Crypto::Bytes codeHash = Crypto::Sha256(NormalizeRecoveryCode(code));

        const Status s = worker.Run([&](Db& db) {
            Stmt a = db.Prepare("SELECT 1 FROM accounts WHERE login_id = ?");
            a.Bind(1, loginId);
            if (a.Step()) return Status::LoginIdTaken;
            Stmt b = db.Prepare("SELECT 1 FROM accounts WHERE display_name = ?");
            b.Bind(1, displayName);
            if (b.Step()) return Status::DisplayNameTaken;
            db.Prepare("INSERT INTO accounts (login_id, display_name, password_hash, recovery_hash, created_at) VALUES (?, ?, ?, ?, ?)")
                .Bind(1, loginId).Bind(2, displayName).Bind(3, hash).BindBlob(4, codeHash.data(), codeHash.size()).Bind(5, now).Run();
            return Status::Ok;
            }).get();
            Result r = Make(s);
            if (s == Status::Ok) r.recoveryCode = code;
            return r;
    }

    Result Login(DbWorker& worker, DbReader& reader, const std::string& loginId, const std::string& password, bool remember,
        const std::string& ip, int64_t now)
    {
        if (!ValidName(loginId) || password.empty() || password.size() > 64) return Make(Status::Failed);
        const std::string ipKey = ip.substr(0, 64);
        Db& rd = reader.Get();
        const auto acc = FindByLoginId(rd, loginId);
        if (acc)
        {
            const int64_t wait = LockedFor(rd, acc->id, ipKey, now);
            if (wait > 0) return Make(Status::Locked, wait);
        }

        // パスワードの照合（DB を握らない）。ID が無くても同じだけ時間をかけ、有る・無いを時間で漏らさない
        Crypto::PwResult pw = Crypto::PwResult::Mismatch;
        if (acc) pw = Crypto::PasswordVerify(acc->passwordHash, password);
        else Crypto::PasswordVerify(DummyHash(), password);
        if (pw == Crypto::PwResult::Busy) return Make(Status::Busy);
        if (!acc) return Make(Status::Failed);
        if (pw != Crypto::PwResult::Ok) return Fail(worker, acc->id, ipKey, now);

        const std::string token = Crypto::ToHex(Crypto::RandomBytes(32));
        const Crypto::Bytes tokenHash = Crypto::Sha256(token);
        const int64_t expiresAt = now + (remember ? REMEMBER_MS : SESSION_MS);
        worker.Run([&](Db& db) {
            Transaction tx(db);
            db.Prepare("DELETE FROM account_login_failures WHERE account_id = ? AND ip = ?").Bind(1, acc->id).Bind(2, ipKey).Run();
            db.Prepare("DELETE FROM account_sessions WHERE expires_at <= ?").Bind(1, now).Run();   // 期限の過ぎたログインを片付ける
            // ログインは1か所だけ（後勝ち。B2c）：前のログインは期限まで残し、置き換えた印を付ける（先の方に理由を返すため）
            db.Prepare("UPDATE account_sessions SET replaced_at = ? WHERE account_id = ? AND replaced_at IS NULL")
                .Bind(1, now).Bind(2, acc->id).Run();
            db.Prepare("INSERT INTO account_sessions (token_hash, account_id, remember, created_at, expires_at, last_used_at) "
                "VALUES (?, ?, ?, ?, ?, ?)")
                .BindBlob(1, tokenHash.data(), tokenHash.size()).Bind(2, acc->id).Bind(3, remember ? 1 : 0)
                .Bind(4, now).Bind(5, expiresAt).Bind(6, now).Run();
            db.Prepare("UPDATE accounts SET last_login_at = ? WHERE id = ?").Bind(1, now).Bind(2, acc->id).Run();
            tx.Commit();
            }).get();
            Result r = Make(Status::Ok);
            r.token = token;
            r.expiresAt = expiresAt;
            r.displayName = acc->displayName;
            return r;
    }

    Result Recover(DbWorker& worker, DbReader& reader, const std::string& loginId, const std::string& code,
        const std::string& newPassword, const std::string& ip, int64_t now)
    {
        const std::string norm = NormalizeRecoveryCode(code);
        if (!ValidName(loginId) || norm.empty()) return Make(Status::Failed);
        if (!ValidPassword(newPassword)) return Make(Status::InvalidPassword);
        const std::string ipKey = ip.substr(0, 64);
        const Crypto::Bytes oldHash = Crypto::Sha256(norm);
        Db& rd = reader.Get();
        const auto acc = FindByLoginId(rd, loginId);
        if (!acc) return Make(Status::Failed);
        const int64_t wait = LockedFor(rd, acc->id, ipKey, now);
        if (wait > 0) return Make(Status::Locked, wait);
        if (!Crypto::SameBytes(oldHash, acc->recoveryHash)) return Fail(worker, acc->id, ipKey, now);

        std::string pwHash;
        if (Crypto::PasswordHash(newPassword, pwHash, g_fastHash) != Crypto::PwResult::Ok) return Make(Status::Busy);
        const std::string newCode = NewRecoveryCode();
        const Crypto::Bytes newHash = Crypto::Sha256(NormalizeRecoveryCode(newCode));
        const bool ok = worker.Run([&](Db& db) {
            Transaction tx(db);
            // 同じコードがほぼ同時に2回使われても、通すのは1回だけ（古いハッシュのままのときだけ書き換える）
            db.Prepare("UPDATE accounts SET password_hash = ?, recovery_hash = ? WHERE id = ? AND recovery_hash = ? AND deleted_at IS NULL")
                .Bind(1, pwHash).BindBlob(2, newHash.data(), newHash.size()).Bind(3, acc->id)
                .BindBlob(4, oldHash.data(), oldHash.size()).Run();
            if (db.Changes() != 1) return false;
            db.Prepare("DELETE FROM account_sessions WHERE account_id = ?").Bind(1, acc->id).Run();
            db.Prepare("DELETE FROM account_login_failures WHERE account_id = ?").Bind(1, acc->id).Run();
            tx.Commit();
            return true;
            }).get();
            if (!ok) return Make(Status::Failed);
            Result r = Make(Status::Ok);
            r.recoveryCode = newCode;
            return r;
    }

    std::optional<Auth> Authenticate(DbWorker& worker, DbReader& reader, const std::string& token, int64_t now, bool* replaced)
    {
        if (replaced) *replaced = false;
        if (token.size() != 64) return std::nullopt;   // 32 バイトの16進
        const Crypto::Bytes tokenHash = Crypto::Sha256(token);
        Stmt st = reader.Get().Prepare(
            "SELECT a.id, a.display_name, s.remember, s.last_used_at, s.replaced_at FROM account_sessions s JOIN accounts a ON a.id = s.account_id "
            "WHERE s.token_hash = ? AND s.expires_at > ? AND a.deleted_at IS NULL");
        st.BindBlob(1, tokenHash.data(), tokenHash.size()).Bind(2, now);
        if (!st.Step()) return std::nullopt;
        if (!st.IsNull(4))
        {
            // 別の場所でログインした（B2c）。このトークンはもう使えない
            if (replaced) *replaced = true;
            return std::nullopt;
        }
        Auth a;
        a.accountId = st.Int64(0);
        a.displayName = st.Text(1);
        // 保存するログインは、使うと期限が延びる。毎回は書かず、前に延ばしてから1時間たったときだけ（待たない）
        if (st.Int64(2) != 0 && now - st.Int64(3) >= EXTEND_EVERY_MS)
        {
            try
            {
                worker.Run([tokenHash, now](Db& db) {
                    db.Prepare("UPDATE account_sessions SET expires_at = ?, last_used_at = ? WHERE token_hash = ?")
                        .Bind(1, now + REMEMBER_MS).Bind(2, now).BindBlob(3, tokenHash.data(), tokenHash.size()).Run();
                    });
            }
            catch (const DbError&) {}   // 延ばし損ねても、次に使ったときに延びる
        }
        return a;
    }

    void Logout(DbWorker& worker, const std::string& token)
    {
        if (token.size() != 64) return;
        const Crypto::Bytes tokenHash = Crypto::Sha256(token);
        worker.Run([&](Db& db) {
            db.Prepare("DELETE FROM account_sessions WHERE token_hash = ?").BindBlob(1, tokenHash.data(), tokenHash.size()).Run();
            }).get();
    }

    Result ChangeDisplayName(DbWorker& worker, int64_t accountId, const std::string& displayName, int64_t now)
    {
        if (!ValidName(displayName)) return Make(Status::InvalidDisplayName);
        const Result r = worker.Run([&](Db& db) {
            Stmt cur = db.Prepare("SELECT name_changed_at FROM accounts WHERE id = ? AND deleted_at IS NULL");
            cur.Bind(1, accountId);
            if (!cur.Step()) return Make(Status::Unauthorized);
            if (!cur.IsNull(0) && now - cur.Int64(0) < NAME_CHANGE_MS) return Make(Status::TooSoon, cur.Int64(0) + NAME_CHANGE_MS - now);
            Stmt taken = db.Prepare("SELECT 1 FROM accounts WHERE display_name = ? AND id <> ?");
            taken.Bind(1, displayName).Bind(2, accountId);
            if (taken.Step()) return Make(Status::DisplayNameTaken);
            db.Prepare("UPDATE accounts SET display_name = ?, name_changed_at = ? WHERE id = ?")
                .Bind(1, displayName).Bind(2, now).Bind(3, accountId).Run();
            return Make(Status::Ok);
            }).get();
            Result out = r;
            if (out.status == Status::Ok) out.displayName = displayName;
            return out;
    }

    Result Delete(DbWorker& worker, DbReader& reader, int64_t accountId, const std::string& password, const std::string& ip, int64_t now)
    {
        if (password.empty() || password.size() > 64) return Make(Status::Failed);
        const std::string ipKey = ip.substr(0, 64);
        Db& rd = reader.Get();
        std::string hash;
        {
            Stmt st = rd.Prepare("SELECT password_hash FROM accounts WHERE id = ? AND deleted_at IS NULL");
            st.Bind(1, accountId);
            if (!st.Step()) return Make(Status::Unauthorized);
            hash = st.Text(0);
        }
        const int64_t wait = LockedFor(rd, accountId, ipKey, now);
        if (wait > 0) return Make(Status::Locked, wait);
        const Crypto::PwResult pw = Crypto::PasswordVerify(hash, password);
        if (pw == Crypto::PwResult::Busy) return Make(Status::Busy);
        if (pw != Crypto::PwResult::Ok) return Fail(worker, accountId, ipKey, now);

        worker.Run([&](Db& db) {
            Transaction tx(db);
            // 行は消さない（過去の試合の記録が指しているため）。NULL どうしは重ならないので、何人消しても UNIQUE に触れない
            db.Prepare("UPDATE accounts SET login_id = NULL, display_name = NULL, password_hash = NULL, recovery_hash = NULL, "
                "deleted_at = ? WHERE id = ? AND deleted_at IS NULL").Bind(1, now).Bind(2, accountId).Run();
            db.Prepare("DELETE FROM account_sessions WHERE account_id = ?").Bind(1, accountId).Run();
            db.Prepare("DELETE FROM account_login_failures WHERE account_id = ?").Bind(1, accountId).Run();
            tx.Commit();
            }).get();
            return Make(Status::Ok);
    }

    Me LoadMe(Db& db, int64_t accountId)
    {
        Me me;
        {
            Stmt a = db.Prepare("SELECT display_name, created_at FROM accounts WHERE id = ?");
            a.Bind(1, accountId);
            if (a.Step()) { me.displayName = a.Text(0); me.createdAt = a.Int64(1); }
        }
        int64_t seasonId = 0;
        {
            Stmt s = db.Prepare("SELECT id, name FROM seasons WHERE ended_at IS NULL ORDER BY id DESC LIMIT 1");
            if (s.Step()) { seasonId = s.Int64(0); me.season = s.Text(1); }
        }
        for (int m = 0; m < 3; ++m)
        {
            ModeRating r;
            r.mode = m;
            me.modes.push_back(r);
        }
        Stmt q = db.Prepare("SELECT mode, mu, sigma, matches, wins, placements_left FROM ratings WHERE account_id = ? AND season_id = ?");
        q.Bind(1, accountId).Bind(2, seasonId);
        while (q.Step())
        {
            const int m = (int)q.Int64(0);
            if (m < 0 || m >= 3) continue;
            ModeRating& r = me.modes[(size_t)m];
            r.mu = q.Double(1);
            r.sigma = q.Double(2);
            r.matches = q.Int64(3);
            r.wins = q.Int64(4);
            r.placementsLeft = q.Int64(5);
        }
        return me;
    }

    bool MakeJoinTicket(Db& db, int64_t accountId, int mode, int64_t now, JoinTicket& out)
    {
        out = JoinTicket{};
        Stmt a = db.Prepare("SELECT display_name, is_test FROM accounts WHERE id = ? AND deleted_at IS NULL");
        a.Bind(1, accountId);
        if (!a.Step()) return false;
        const std::string name = a.Text(0);
        out.body.mode = (uint8_t)mode;
        out.body.flags = a.Int64(1) != 0 ? TICKET_TEST : 0;
        out.body.accountId = accountId;
        out.body.expiresMs = now + JOIN_TICKET_LIFE_MS;
        std::memcpy(out.body.name, name.data(), std::min(name.size(), sizeof(out.body.name)));
        // 強さは今のシーズンのそのモードの行。まだランク戦に出ていなければ最初の値
        out.body.mu = (float)MU0;
        out.body.sigma = (float)SIGMA0;
        Stmt r = db.Prepare("SELECT r.mu, r.sigma FROM ratings r JOIN seasons s ON s.id = r.season_id "
            "WHERE r.account_id = ? AND r.mode = ? AND s.ended_at IS NULL ORDER BY s.id DESC LIMIT 1");
        r.Bind(1, accountId).Bind(2, mode);
        if (r.Step())
        {
            out.body.mu = (float)r.Double(0);
            out.body.sigma = (float)r.Double(1);
        }
        const Crypto::Bytes nonce = Crypto::RandomBytes(sizeof(out.body.nonce));
        std::memcpy(out.body.nonce, nonce.data(), sizeof(out.body.nonce));
        return true;
    }

    void UseFastHashForTests(bool on)
    {
        g_fastHash = on;
    }
}