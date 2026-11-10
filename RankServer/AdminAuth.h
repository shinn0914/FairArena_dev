#pragma once
#include "Crypto.h"
#include "DbWorker.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

/**
 * @file AdminAuth.h
 * @brief 管理者・機器（クライアント証明書）・ログイン・Cookie・トークン（設計書 9節）。
 *
 *        守りは4枚：機器の証明書（nginx が確かめ、ここでも登録済みかを見る）・パスワード（Argon2id）・
 *        TOTP・ログインの記録。ログインは「読む → パスワードの計算は DB の外 → 書く（DB 係）」の順にする。
 *        パスワードの計算は 0.1 秒以上かかるので、その間 DB を握らない。
 */
namespace AdminAuth
{
    constexpr int64_t SESSION_MS = 8LL * 60 * 60 * 1000;   ///< ブラウザのログインの長さ（8時間）
    constexpr int     LOCK_FAILS = 5;                      ///< 「管理者名＋IP」ごとに、この回数続けて失敗したら止める
    constexpr int64_t LOCK_MS = 5LL * 60 * 1000;           ///< 止める長さ（5分）
    constexpr int     TOKEN_DAYS = 30;                     ///< 専用の道具のトークンの、初めの期限（日）
    constexpr const char* COOKIE_NAME = "fa_admin";
    constexpr const char* TOTP_ISSUER = "FAIR ARENA";

    /// @brief 管理者・機器・トークンの名前：1〜32 文字の英数字と _ . -
    bool ValidName(const std::string& s);
    /// @brief 機器の証明書の指紋を、nginx の $ssl_client_fingerprint と同じ形（SHA-1 の16進・小文字・: なし）にそろえる。
    ///        形が違えば空の文字列
    std::string NormalizeFingerprint(const std::string& s);

    // ---------------- 命令（EC2 の上の RankServer --create-admin など。書き込み）----------------
    int64_t CreateAdmin(Db& db, const std::string& name, const std::string& passwordHash, const Crypto::Bytes& secret, int64_t now);
    bool SetTotpSecret(Db& db, const std::string& name, const Crypto::Bytes& secret);   ///< 使った番号も 0 に戻す
    bool SetPasswordHash(Db& db, const std::string& name, const std::string& hash);
    void AddDevice(Db& db, const std::string& name, const std::string& fingerprint, int64_t now);
    bool RevokeDevice(Db& db, const std::string& name, int64_t now);
    void CreateToken(Db& db, const std::string& tokenName, const std::string& adminName, const Crypto::Bytes& tokenHash,
        int64_t now, int64_t expiresAt);
    bool RevokeToken(Db& db, const std::string& tokenName, int64_t now);

    // ---------------- 読む ----------------
    struct Admin
    {
        int64_t id = 0;
        std::string name;
        std::string passwordHash;
        Crypto::Bytes secret;
        int64_t lastStep = 0;
        bool disabled = false;
    };
    std::optional<Admin> FindAdmin(Db& db, const std::string& name);
    /// @brief 使える（取り消していない）機器の番号
    std::optional<int64_t> ActiveDevice(Db& db, const std::string& fingerprint);

    /// @brief ログインしている管理者
    struct Auth
    {
        int64_t adminId = 0;
        std::string adminName;
        bool viaToken = false;
        int64_t deviceId = 0;     ///< Cookie のときは、ログインした機器（0＝確かめていない）
        int64_t createdAt = 0;    ///< Cookie のときは、ログインした時刻
    };
    /// @brief Cookie の値から（期限内・管理者が使える）
    std::optional<Auth> BySession(Db& db, const std::string& cookieValue, int64_t now);
    /// @brief 専用の道具のトークンから（期限内・取り消していない・管理者が使える）
    std::optional<Auth> ByToken(Db& db, const std::string& token, int64_t now);

    struct LoginRow { int64_t ts = 0; std::string name, result, device, ip; };
    std::vector<LoginRow> RecentLogins(Db& db, int limit);

    /// @brief 前回のログイン（今のログインより前の、最後の成功）と、その後の失敗の数
    struct Previous { int64_t ts = 0; std::string ip, device; int failuresSince = 0; };
    Previous PreviousLogin(Db& db, const std::string& adminName, int64_t beforeTs);

    // ---------------- ログイン ----------------
    enum class LoginStatus { Ok, Failed, Locked, Busy, NoDevice, BadRequest };
    struct LoginRequest
    {
        std::string name, password, code;
        std::string fingerprint;   ///< nginx が渡した、機器の証明書の指紋
        std::string ip;
        bool devNoCert = false;    ///< 手元の開発だけ：機器の確かめを外す
    };
    struct LoginResult
    {
        LoginStatus status = LoginStatus::Failed;
        std::string cookieValue;   ///< Ok のときだけ（DB にはこの SHA-256 だけを残す）
        std::string adminName;
    };
    LoginResult Login(DbWorker& worker, DbReader& reader, const LoginRequest& req, int64_t now);

    /// @brief ログアウト（サーバー側の Cookie の記録も消す）
    void Logout(DbWorker& worker, const std::string& cookieValue);
}
