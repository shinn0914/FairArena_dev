/**
 * @file AdminAuth.cpp
 * @brief 管理者・機器・ログイン・Cookie・トークン。
 */
#include "AdminAuth.h"
#include <mutex>

namespace
{
    /// @brief 名前が無い管理者のときにも、同じだけ時間をかけるための、使わないパスワードの文字列
    ///        （時間の差で「その名前の管理者がいるか」を当てさせない）
    const std::string& DummyHash()
    {
        static std::once_flag once;
        static std::string h;
        std::call_once(once, [] { Crypto::PasswordHash(Crypto::ToHex(Crypto::RandomBytes(16)), h); });
        return h;
    }

    /// @brief ログインの記録を1行足す（DB 係の中で呼ぶ）
    void InsertLogin(Db& db, int64_t now, const std::string& name, int64_t adminId, const std::string& result,
        int64_t deviceId, const std::string& ip)
    {
        Stmt st = db.Prepare("INSERT INTO admin_logins (ts, admin_name, admin_id, result, device_id, ip) VALUES (?, ?, ?, ?, ?, ?)");
        st.Bind(1, now).Bind(2, name.substr(0, 32));
        if (adminId > 0) st.Bind(3, adminId); else st.BindNull(3);
        st.Bind(4, result);
        if (deviceId > 0) st.Bind(5, deviceId); else st.BindNull(5);
        st.Bind(6, ip.substr(0, 64));
        st.Run();
    }

    /// @brief 失敗を1つ数え、LOCK_FAILS 回目なら止める（DB 係の中で呼ぶ）
    void CountFailure(Db& db, const std::string& name, const std::string& ip, int64_t now)
    {
        db.Prepare(
            "INSERT INTO admin_login_failures (admin_name, ip, failed_count, locked_until) VALUES (?, ?, 1, 0) "
            "ON CONFLICT (admin_name, ip) DO UPDATE SET failed_count = admin_login_failures.failed_count + 1, "
            "locked_until = CASE WHEN admin_login_failures.failed_count + 1 >= ? THEN ? ELSE admin_login_failures.locked_until END")
            .Bind(1, name.substr(0, 32)).Bind(2, ip.substr(0, 64)).Bind(3, AdminAuth::LOCK_FAILS).Bind(4, now + AdminAuth::LOCK_MS).Run();
    }
}

bool AdminAuth::ValidName(const std::string& s)
{
    if (s.empty() || s.size() > 32) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-'))
            return false;
    return true;
}

std::string AdminAuth::NormalizeFingerprint(const std::string& s)
{
    std::string o;
    for (char c : s)
    {
        if (c == ':') continue;
        if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return std::string();
        o.push_back(c);
    }
    return o.size() == 40 ? o : std::string();   // SHA-1 は 20 バイト＝16進で 40 文字
}

// ---------------- 命令 ----------------

int64_t AdminAuth::CreateAdmin(Db& db, const std::string& name, const std::string& passwordHash, const Crypto::Bytes& secret, int64_t now)
{
    Stmt st = db.Prepare("INSERT INTO admins (name, password_hash, totp_secret, created_at) VALUES (?, ?, ?, ?) RETURNING id");
    st.Bind(1, name).Bind(2, passwordHash).BindBlob(3, secret.data(), secret.size()).Bind(4, now);
    st.Step();
    return st.Int64(0);
}

bool AdminAuth::SetTotpSecret(Db& db, const std::string& name, const Crypto::Bytes& secret)
{
    db.Prepare("UPDATE admins SET totp_secret = ?, totp_last_step = 0 WHERE name = ?")
        .BindBlob(1, secret.data(), secret.size()).Bind(2, name).Run();
    return db.Changes() == 1;
}

bool AdminAuth::SetPasswordHash(Db& db, const std::string& name, const std::string& hash)
{
    db.Prepare("UPDATE admins SET password_hash = ? WHERE name = ?").Bind(1, hash).Bind(2, name).Run();
    return db.Changes() == 1;
}

void AdminAuth::AddDevice(Db& db, const std::string& name, const std::string& fingerprint, int64_t now)
{
    db.Prepare("INSERT INTO admin_devices (name, fingerprint, created_at) VALUES (?, ?, ?)")
        .Bind(1, name).Bind(2, fingerprint).Bind(3, now).Run();
}

bool AdminAuth::RevokeDevice(Db& db, const std::string& name, int64_t now)
{
    db.Prepare("UPDATE admin_devices SET revoked_at = ? WHERE name = ? AND revoked_at IS NULL").Bind(1, now).Bind(2, name).Run();
    const bool changed = db.Changes() == 1;
    // その機器でログインしているブラウザも、すぐ使えなくする
    db.Prepare("DELETE FROM admin_sessions WHERE device_id IN (SELECT id FROM admin_devices WHERE name = ?)").Bind(1, name).Run();
    return changed;
}

void AdminAuth::CreateToken(Db& db, const std::string& tokenName, const std::string& adminName, const Crypto::Bytes& tokenHash,
    int64_t now, int64_t expiresAt)
{
    const auto admin = FindAdmin(db, adminName);
    if (!admin) throw DbError("管理者 " + adminName + " がいません");
    db.Prepare("INSERT INTO admin_tokens (name, token_hash, admin_id, created_at, expires_at) VALUES (?, ?, ?, ?, ?)")
        .Bind(1, tokenName).BindBlob(2, tokenHash.data(), tokenHash.size()).Bind(3, admin->id).Bind(4, now).Bind(5, expiresAt).Run();
}

bool AdminAuth::RevokeToken(Db& db, const std::string& tokenName, int64_t now)
{
    db.Prepare("UPDATE admin_tokens SET revoked_at = ? WHERE name = ? AND revoked_at IS NULL").Bind(1, now).Bind(2, tokenName).Run();
    return db.Changes() == 1;
}

// ---------------- 読む ----------------

std::optional<AdminAuth::Admin> AdminAuth::FindAdmin(Db& db, const std::string& name)
{
    Stmt st = db.Prepare("SELECT id, name, password_hash, totp_secret, totp_last_step, disabled_at FROM admins WHERE name = ?");
    st.Bind(1, name);
    if (!st.Step()) return std::nullopt;
    Admin a;
    a.id = st.Int64(0);
    a.name = st.Text(1);
    a.passwordHash = st.Text(2);
    a.secret = st.Blob(3);
    a.lastStep = st.Int64(4);
    a.disabled = !st.IsNull(5);
    return a;
}

std::optional<int64_t> AdminAuth::ActiveDevice(Db& db, const std::string& fingerprint)
{
    const std::string fp = NormalizeFingerprint(fingerprint);
    if (fp.empty()) return std::nullopt;
    Stmt st = db.Prepare("SELECT id FROM admin_devices WHERE fingerprint = ? AND revoked_at IS NULL");
    st.Bind(1, fp);
    if (!st.Step()) return std::nullopt;
    return st.Int64(0);
}

std::optional<AdminAuth::Auth> AdminAuth::BySession(Db& db, const std::string& cookieValue, int64_t now)
{
    if (cookieValue.size() != 64) return std::nullopt;   // 32 バイトの16進
    const Crypto::Bytes h = Crypto::Sha256(cookieValue);
    Stmt st = db.Prepare(
        "SELECT a.id, a.name, s.device_id, s.created_at FROM admin_sessions s JOIN admins a ON a.id = s.admin_id "
        "WHERE s.token_hash = ? AND s.expires_at > ? AND a.disabled_at IS NULL");
    st.BindBlob(1, h.data(), h.size()).Bind(2, now);
    if (!st.Step()) return std::nullopt;
    Auth a;
    a.adminId = st.Int64(0);
    a.adminName = st.Text(1);
    a.deviceId = st.IsNull(2) ? 0 : st.Int64(2);
    a.createdAt = st.Int64(3);
    return a;
}

std::optional<AdminAuth::Auth> AdminAuth::ByToken(Db& db, const std::string& token, int64_t now)
{
    if (token.size() != 64) return std::nullopt;
    const Crypto::Bytes h = Crypto::Sha256(token);
    Stmt st = db.Prepare(
        "SELECT a.id, a.name, t.created_at FROM admin_tokens t JOIN admins a ON a.id = t.admin_id "
        "WHERE t.token_hash = ? AND t.revoked_at IS NULL AND t.expires_at > ? AND a.disabled_at IS NULL");
    st.BindBlob(1, h.data(), h.size()).Bind(2, now);
    if (!st.Step()) return std::nullopt;
    Auth a;
    a.adminId = st.Int64(0);
    a.adminName = st.Text(1);
    a.viaToken = true;
    a.createdAt = st.Int64(2);
    return a;
}

std::vector<AdminAuth::LoginRow> AdminAuth::RecentLogins(Db& db, int limit)
{
    std::vector<LoginRow> rows;
    Stmt st = db.Prepare(
        "SELECT l.ts, l.admin_name, l.result, COALESCE(d.name, ''), l.ip FROM admin_logins l "
        "LEFT JOIN admin_devices d ON d.id = l.device_id ORDER BY l.id DESC LIMIT ?");
    st.Bind(1, limit);
    while (st.Step()) rows.push_back({ st.Int64(0), st.Text(1), st.Text(2), st.Text(3), st.Text(4) });
    return rows;
}

AdminAuth::Previous AdminAuth::PreviousLogin(Db& db, const std::string& adminName, int64_t beforeTs)
{
    Previous p;
    Stmt st = db.Prepare(
        "SELECT l.ts, l.ip, COALESCE(d.name, '') FROM admin_logins l LEFT JOIN admin_devices d ON d.id = l.device_id "
        "WHERE l.admin_name = ? COLLATE NOCASE AND l.result = 'ok' AND l.ts < ? ORDER BY l.ts DESC LIMIT 1");
    st.Bind(1, adminName).Bind(2, beforeTs);
    if (st.Step()) { p.ts = st.Int64(0); p.ip = st.Text(1); p.device = st.Text(2); }
    Stmt f = db.Prepare("SELECT count(*) FROM admin_logins WHERE admin_name = ? COLLATE NOCASE AND result <> 'ok' AND ts > ?");
    f.Bind(1, adminName).Bind(2, p.ts);
    f.Step();
    p.failuresSince = (int)f.Int64(0);
    return p;
}

// ---------------- ログイン ----------------

AdminAuth::LoginResult AdminAuth::Login(DbWorker& worker, DbReader& reader, const LoginRequest& req, int64_t now)
{
    LoginResult res;
    const std::string ip = req.ip.empty() ? "?" : req.ip;
    auto record = [&](const std::string& name, int64_t adminId, const std::string& result, int64_t deviceId, bool fail) {
        worker.Run([=](Db& db) {
            Transaction tx(db);
            if (fail) CountFailure(db, name, ip, now);
            InsertLogin(db, now, name, adminId, result, deviceId, ip);
            tx.Commit();
            }).get();
        };

    // 1) 形の確かめ。名前が変なら記録の名前も伏せる
    const bool shapeOk = ValidName(req.name) && req.password.size() <= 128 && req.code.size() <= 16;
    if (!shapeOk)
    {
        record("(invalid)", 0, "bad_request", 0, false);
        res.status = LoginStatus::BadRequest;
        return res;
    }

    // 2) 機器（nginx が確かめた証明書が、登録済みで取り消していないか）
    Db& rd = reader.Get();
    int64_t deviceId = 0;
    if (!req.devNoCert)
    {
        const auto dev = ActiveDevice(rd, req.fingerprint);
        if (!dev)
        {
            record(req.name, 0, "no_device", 0, false);
            res.status = LoginStatus::NoDevice;
            return res;
        }
        deviceId = *dev;
    }

    // 3) 止められているか（期限が過ぎた行は数えない）
    {
        Stmt st = rd.Prepare("SELECT locked_until FROM admin_login_failures WHERE admin_name = ? AND ip = ?");
        st.Bind(1, req.name).Bind(2, ip.substr(0, 64));
        if (st.Step() && st.Int64(0) > now)
        {
            record(req.name, 0, "locked", deviceId, false);
            res.status = LoginStatus::Locked;
            return res;
        }
    }

    // 4) パスワード（DB を握らずに計算する）と TOTP
    const auto admin = FindAdmin(rd, req.name);
    Crypto::PwResult pw = Crypto::PwResult::Mismatch;
    if (admin) pw = Crypto::PasswordVerify(admin->passwordHash, req.password);
    else Crypto::PasswordVerify(DummyHash(), req.password);   // 名前が無くても同じだけ時間をかける
    if (pw == Crypto::PwResult::Busy)
    {
        res.status = LoginStatus::Busy;
        return res;
    }
    int64_t step = 0;
    const bool codeOk = admin && Crypto::TotpVerify(admin->secret, req.code, now, admin->lastStep, step);

    // 5) 書く（DB 係）
    if (!admin || pw != Crypto::PwResult::Ok || !codeOk || admin->disabled)
    {
        const char* why = !admin ? "unknown_name" : (pw != Crypto::PwResult::Ok ? "bad_password" : (!codeOk ? "bad_code" : "disabled"));
        // 期限が過ぎた止めは消してから数え直す
        worker.Run([=](Db& db) {
            Transaction tx(db);
            db.Prepare("DELETE FROM admin_login_failures WHERE locked_until > 0 AND locked_until <= ?").Bind(1, now).Run();
            CountFailure(db, req.name, ip, now);
            InsertLogin(db, now, req.name, admin ? admin->id : 0, why, deviceId, ip);
            tx.Commit();
            }).get();
            res.status = LoginStatus::Failed;
            return res;
    }

    const std::string cookie = Crypto::ToHex(Crypto::RandomBytes(32));
    const Crypto::Bytes cookieHash = Crypto::Sha256(cookie);
    const int64_t adminId = admin->id;
    const bool ok = worker.Run([=](Db& db) {
        Transaction tx(db);
        // 同じコードがほぼ同時に2回届いても、通すのは1回だけ（番号を進められた方だけ）
        db.Prepare("UPDATE admins SET totp_last_step = ? WHERE id = ? AND totp_last_step < ?")
            .Bind(1, step).Bind(2, adminId).Bind(3, step).Run();
        if (db.Changes() != 1)
        {
            CountFailure(db, req.name, ip, now);
            InsertLogin(db, now, req.name, adminId, "bad_code", deviceId, ip);
            tx.Commit();
            return false;
        }
        db.Prepare("DELETE FROM admin_login_failures WHERE admin_name = ? AND ip = ?").Bind(1, req.name).Bind(2, ip.substr(0, 64)).Run();
        db.Prepare("DELETE FROM admin_sessions WHERE expires_at <= ?").Bind(1, now).Run();   // 期限の過ぎた Cookie の記録を片付ける
        Stmt s = db.Prepare("INSERT INTO admin_sessions (token_hash, admin_id, device_id, created_at, expires_at, last_used_at) VALUES (?, ?, ?, ?, ?, ?)");
        s.BindBlob(1, cookieHash.data(), cookieHash.size()).Bind(2, adminId);
        if (deviceId > 0) s.Bind(3, deviceId); else s.BindNull(3);
        s.Bind(4, now).Bind(5, now + SESSION_MS).Bind(6, now).Run();
        InsertLogin(db, now, req.name, adminId, "ok", deviceId, ip);
        tx.Commit();
        return true;
        }).get();

        if (!ok)
        {
            res.status = LoginStatus::Failed;
            return res;
        }
        res.status = LoginStatus::Ok;
        res.cookieValue = cookie;
        res.adminName = admin->name;
        return res;
}

void AdminAuth::Logout(DbWorker& worker, const std::string& cookieValue)
{
    if (cookieValue.size() != 64) return;
    const Crypto::Bytes h = Crypto::Sha256(cookieValue);
    worker.Run([h](Db& db) {
        db.Prepare("DELETE FROM admin_sessions WHERE token_hash = ?").BindBlob(1, h.data(), h.size()).Run();
        }).get();
}