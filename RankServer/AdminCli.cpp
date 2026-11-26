/**
 * @file AdminCli.cpp
 * @brief 管理者・機器・トークンを作る命令。
 */
#include "AdminCli.h"
#include "AdminAuth.h"
#include "HttpApi.h"
#include "Qr.h"
#include "Schema.h"
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace
{
    const char* const COMMANDS[] = { "--create-admin", "--reset-totp", "--reset-password", "--add-device",
                                     "--revoke-device", "--create-token", "--revoke-token", "--list" };

    /// @brief "--name=値" の値。無ければ空
    std::string Value(const std::vector<std::string>& args, const char* name)
    {
        const std::string p = std::string(name) + "=";
        for (const auto& a : args)
            if (a.rfind(p, 0) == 0) return a.substr(p.size());
        return std::string();
    }

    bool Has(const std::vector<std::string>& args, const char* name)
    {
        for (const auto& a : args)
            if (a == name || a.rfind(std::string(name) + "=", 0) == 0) return true;
        return false;
    }

    /// @brief 時刻を "2026-11-10 13:45" の形に（UTC）
    std::string Time(int64_t ms)
    {
        if (ms <= 0) return "-";
        const time_t t = (time_t)(ms / 1000);
        std::tm tm{};
#ifdef _WIN32
        gmtime_s(&tm, &t);
#else
        gmtime_r(&t, &tm);
#endif
        char b[32];
        std::strftime(b, sizeof(b), "%Y-%m-%d %H:%M", &tm);
        return std::string(b) + " UTC";
    }

    /// @brief TOTP の登録の案内：QR と、手で打ち込むときのセットアップキー（4 文字ずつ区切る）
    void PrintTotp(const std::string& name, const Crypto::Bytes& secret)
    {
        const std::string uri = Crypto::TotpUri(AdminAuth::TOTP_ISSUER, name, secret);
        std::printf("\n認証アプリ（スマホの Google Authenticator・PC の KeePassXC など）で、この QR を読み取ってください。\n");
        std::printf("予備として、別のアプリでも同じ QR を読み取っておけます。\n\n%s\n", Qr::ToText(uri).c_str());
        const std::string key = Crypto::Base32Encode(secret);
        std::string grouped;
        for (size_t i = 0; i < key.size(); ++i) { if (i && i % 4 == 0) grouped += ' '; grouped += key[i]; }
        std::printf("読み取れないときは、アプリの「セットアップキーを入力」にこれを打ち込みます（時間ベース・6桁・30秒）：\n  %s\n", grouped.c_str());
    }

    /// @brief 新しいパスワードを作って、Argon2id の文字列にする
    bool NewPasswordHash(std::string& password, std::string& hash)
    {
        password = Crypto::NewPassword();
        return Crypto::PasswordHash(password, hash) == Crypto::PwResult::Ok;
    }
}

bool AdminCli::HasCommand(const std::vector<std::string>& args)
{
    for (const char* c : COMMANDS)
        if (Has(args, c)) return true;
    return false;
}

int AdminCli::Run(const std::vector<std::string>& args, const std::string& dbConn, const std::string& migrateConn)
{
    Db db;
    try
    {
        {
            Db mig;
            mig.Open(migrateConn);
            Schema::Migrate(mig);
        }
        db.Open(dbConn);
        const int64_t now = NowMs();

        if (Has(args, "--create-admin"))
        {
            const std::string name = Value(args, "--create-admin");
            if (!AdminAuth::ValidName(name)) { std::printf("[Rank] 名前は 1〜32 文字の英数字と _ . - にしてください\n"); return 2; }
            std::string password, hash;
            if (!NewPasswordHash(password, hash)) { std::printf("[Rank] パスワードを作れませんでした\n"); return 1; }
            const Crypto::Bytes secret = Crypto::RandomBytes(Crypto::TOTP_SECRET_BYTES);
            AdminAuth::CreateAdmin(db, name, hash, secret, now);
            std::printf("[Rank] 管理者 %s を作りました。パスワードと QR は今しか出ません。控えてから画面を閉じてください。\n\n", name.c_str());
            std::printf("パスワード：%s\n", password.c_str());
            PrintTotp(name, secret);
            return 0;
        }
        if (Has(args, "--reset-totp"))
        {
            const std::string name = Value(args, "--reset-totp");
            const Crypto::Bytes secret = Crypto::RandomBytes(Crypto::TOTP_SECRET_BYTES);
            if (!AdminAuth::SetTotpSecret(db, name, secret)) { std::printf("[Rank] 管理者 %s がいません\n", name.c_str()); return 1; }
            std::printf("[Rank] %s の TOTP を作り直しました。前のアプリの登録は使えなくなります。\n", name.c_str());
            PrintTotp(name, secret);
            return 0;
        }
        if (Has(args, "--reset-password"))
        {
            const std::string name = Value(args, "--reset-password");
            std::string password, hash;
            if (!NewPasswordHash(password, hash)) { std::printf("[Rank] パスワードを作れませんでした\n"); return 1; }
            if (!AdminAuth::SetPasswordHash(db, name, hash)) { std::printf("[Rank] 管理者 %s がいません\n", name.c_str()); return 1; }
            std::printf("[Rank] %s のパスワードを作り直しました（今しか出ません）：%s\n", name.c_str(), password.c_str());
            return 0;
        }
        if (Has(args, "--add-device"))
        {
            const std::string name = Value(args, "--add-device");
            const std::string fp = AdminAuth::NormalizeFingerprint(Value(args, "--fingerprint"));
            if (!AdminAuth::ValidName(name)) { std::printf("[Rank] 機器の名前は 1〜32 文字の英数字と _ . - にしてください\n"); return 2; }
            if (fp.empty()) { std::printf("[Rank] --fingerprint= に証明書の SHA-1 の指紋（16進 40 文字、: はあってもよい）を入れてください\n"); return 2; }
            AdminAuth::AddDevice(db, name, fp, now);
            std::printf("[Rank] 機器 %s を登録しました（指紋 %s）\n", name.c_str(), fp.c_str());
            return 0;
        }
        if (Has(args, "--revoke-device"))
        {
            const std::string name = Value(args, "--revoke-device");
            if (!AdminAuth::RevokeDevice(db, name, now)) { std::printf("[Rank] 使える機器 %s がありません\n", name.c_str()); return 1; }
            std::printf("[Rank] 機器 %s を取り消しました。その機器のログインも消しました。nginx の CRL も更新してください\n", name.c_str());
            return 0;
        }
        if (Has(args, "--create-token"))
        {
            const std::string name = Value(args, "--create-token");
            const std::string admin = Value(args, "--admin");
            const std::string d = Value(args, "--days");
            const int days = d.empty() ? AdminAuth::TOKEN_DAYS : std::atoi(d.c_str());
            if (!AdminAuth::ValidName(name) || days < 1 || days > 365)
            {
                std::printf("[Rank] トークンの名前（英数字と _ . -）と、--days=1〜365 を確かめてください\n"); return 2;
            }
            const std::string token = Crypto::ToHex(Crypto::RandomBytes(32));
            AdminAuth::CreateToken(db, name, admin, Crypto::Sha256(token), now, now + (int64_t)days * 24 * 60 * 60 * 1000);
            std::printf("[Rank] トークン %s を作りました（%s・%d 日、今しか出ません）：\n%s\n", name.c_str(), admin.c_str(), days, token.c_str());
            return 0;
        }
        if (Has(args, "--revoke-token"))
        {
            const std::string name = Value(args, "--revoke-token");
            if (!AdminAuth::RevokeToken(db, name, now)) { std::printf("[Rank] 使えるトークン %s がありません\n", name.c_str()); return 1; }
            std::printf("[Rank] トークン %s を取り消しました\n", name.c_str());
            return 0;
        }
        if (Has(args, "--list"))
        {
            std::printf("管理者：\n");
            Stmt a = db.Prepare("SELECT name, created_at, disabled_at FROM admins ORDER BY id");
            while (a.Step()) std::printf("  %-20s 作成 %s%s\n", a.Text(0).c_str(), Time(a.Int64(1)).c_str(), a.IsNull(2) ? "" : "（使えない）");
            std::printf("機器：\n");
            Stmt d = db.Prepare("SELECT name, fingerprint, created_at, revoked_at FROM admin_devices ORDER BY id");
            while (d.Step()) std::printf("  %-20s %s…  登録 %s%s\n", d.Text(0).c_str(), d.Text(1).substr(0, 12).c_str(),
                Time(d.Int64(2)).c_str(), d.IsNull(3) ? "" : "（取り消し済み）");
            std::printf("トークン：\n");
            Stmt t = db.Prepare("SELECT t.name, a.name, t.expires_at, t.revoked_at FROM admin_tokens t JOIN admins a ON a.id = t.admin_id ORDER BY t.id");
            while (t.Step()) std::printf("  %-20s %-16s 期限 %s%s\n", t.Text(0).c_str(), t.Text(1).c_str(), Time(t.Int64(2)).c_str(),
                t.IsNull(3) ? "" : "（取り消し済み）");
            return 0;
        }
    }
    catch (const DbError& e)
    {
        std::printf("[Rank] 失敗しました: %s\n", e.what());
        return 1;
    }
    return 2;
}