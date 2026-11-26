#pragma once
#include <string>
#include <vector>

/**
 * @file AdminCli.h
 * @brief 管理者・機器・トークンを作る命令（EC2 の上で SSH から打つ。Web からは作れない）。
 *
 *        RankServer --db=… --create-admin=名前              パスワードと TOTP の QR を1回だけ出す
 *        RankServer --db=… --reset-totp=名前                TOTP を作り直して QR を出す（スマホをなくしたとき）
 *        RankServer --db=… --reset-password=名前            パスワードを作り直して出す
 *        RankServer --db=… --add-device=名前 --fingerprint=指紋   機器（クライアント証明書）を登録する
 *        RankServer --db=… --revoke-device=名前             機器を取り消す（その機器のログインも消える）
 *        RankServer --db=… --create-token=名前 --admin=管理者 [--days=30]   専用の道具のトークンを1回だけ出す
 *        RankServer --db=… --revoke-token=名前
 *        RankServer --db=… --list                           管理者・機器・トークンの一覧
 *
 *        EC2 では、ランクサーバーと同じ OS の利用者（fairrank）で、同じ --db と --db-migrate を付けて打つ。
 */
namespace AdminCli
{
    /// @brief 引数に命令が入っているか（入っていれば、サーバーとしては起動しない）
    bool HasCommand(const std::vector<std::string>& args);

    /// @brief 表の形を上げて（migrateConn）から命令を実行し（dbConn）、終わりの値（0＝成功）を返す
    int Run(const std::vector<std::string>& args, const std::string& dbConn, const std::string& migrateConn);
}
