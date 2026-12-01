#pragma once
#include "Crypto.h"
#include "DbWorker.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct JoinTicket;   // Net/JoinTicket.h（参加券、B2c）

/**
 * @file PlayerAuth.h
 * @brief プレイヤーのアカウント（ランク設計 v8 の3節、B2a）：登録・ログイン・ログインのトークン・ログアウト・
 *        自分の情報・復旧・表示名・削除。
 *
 *        パスワードは Argon2id（同時に1つまで。1回 64MB を使うため）。トークンと復旧コードは十分長い乱数なので、
 *        SHA-256 だけを DB に残す（DB が漏れても、そのままでは使えない）。
 *        失敗は「アカウント＋IP」ごとに数え、5回で5分止める。ほかの場所からの本人のログインは止めない。
 *        どの処理も「読む（読み取りの接続）→ パスワードの計算は DB の外 → 書く（DB 係）」の順にし、
 *        計算の間 DB を握らない。書くのは DB 係の1本だけなので、「確かめてから書く」の間にほかの書き込みは割り込まない。
 */
namespace PlayerAuth
{
    constexpr int64_t SESSION_MS = 12LL * 60 * 60 * 1000;        ///< 保存しないログインの長さ（12時間）
    constexpr int64_t REMEMBER_MS = 7LL * 24 * 60 * 60 * 1000;   ///< 保存するログインの長さ（7日。使うと延びる）
    constexpr int64_t EXTEND_EVERY_MS = 60LL * 60 * 1000;        ///< 保存するログインを延ばすのは、前に延ばしてから1時間たったときだけ
    constexpr int     LOCK_FAILS = 5;                            ///< 「アカウント＋IP」ごとに、この回数続けて失敗したら止める
    constexpr int64_t LOCK_MS = 5LL * 60 * 1000;                 ///< 止める長さ（5分）
    constexpr int64_t NAME_CHANGE_MS = 24LL * 60 * 60 * 1000;    ///< 表示名を変えられる間隔（1日に1回）
    constexpr int     PLACEMENT_MATCHES = 5;                     ///< 判定中の試合数（この数のランク戦の後に段位を出す）
    constexpr double  MU0 = 25.0;                                ///< 強さの見込みの最初の値（OpenSkill）
    constexpr double  SIGMA0 = 25.0 / 3.0;                       ///< 確かさの最初の値

    /// @brief ログイン ID・表示名の形：英数字と _、3〜16文字（HUD のフォントが持つ字だけ）
    bool ValidName(const std::string& s);
    /// @brief パスワードの形：8〜64文字の英数字と記号（空白と ASCII の外は断る）
    bool ValidPassword(const std::string& s);
    /// @brief 新しい復旧コード。見間違えやすい字（I・O・0・1）を除いた32字から16字（80bit）、4字ごとに - を入れる
    std::string NewRecoveryCode();
    /// @brief 入力された復旧コードを、比べる形（- と空白を除いて大文字）にそろえる。形が違えば空
    std::string NormalizeRecoveryCode(const std::string& s);

    /// @brief 段位（控えめな値 μ−3σ で決める。ブロンズ〜マスターの6段階×3。区切りは下を含み上を含まない）
    struct Tier
    {
        int index = 0;            ///< 0（ブロンズ1）〜17（マスター3）
        const char* name = "";    ///< bronze・silver・gold・platinum・diamond・master
        int division = 1;         ///< 1〜3
    };
    Tier TierOf(double conservative);

    enum class Status
    {
        Ok, BadRequest, InvalidLoginId, InvalidDisplayName, InvalidPassword,
        LoginIdTaken, DisplayNameTaken, Failed, Locked, Busy, TooSoon, Unauthorized
    };

    struct Result
    {
        Status status = Status::Failed;
        std::string recoveryCode;   ///< 登録・復旧で Ok のとき（見せるのは1回だけ。DB にはこの SHA-256 だけ）
        std::string token;          ///< ログインで Ok のとき（DB にはこの SHA-256 だけ）
        int64_t expiresAt = 0;      ///< ログインのトークンの期限
        std::string displayName;
        int64_t retryAfterMs = 0;   ///< Locked・TooSoon のとき、やり直せるまで
    };

    Result Register(DbWorker& worker, DbReader& reader, const std::string& loginId, const std::string& password,
        const std::string& displayName, int64_t now);
    /// @brief ログイン。ログインは1か所だけ（後勝ち）：通ったら、そのアカウントの前のログインに置き換えた印を付けて使えなくする（B2c）
    Result Login(DbWorker& worker, DbReader& reader, const std::string& loginId, const std::string& password, bool remember,
        const std::string& ip, int64_t now);
    /// @brief 復旧コードでパスワードを変える。通ったら新しい復旧コードを出し、そのアカウントのログインを全部消す
    Result Recover(DbWorker& worker, DbReader& reader, const std::string& loginId, const std::string& code,
        const std::string& newPassword, const std::string& ip, int64_t now);

    /// @brief ログインしているプレイヤー
    struct Auth
    {
        int64_t accountId = 0;
        std::string displayName;
    };
    /// @brief トークンから（期限内・削除していない）。保存するログインなら期限を延ばす。
    ///        別の場所でのログインに置き換えられたトークンなら空を返し、replaced に true を入れる（B2c）
    std::optional<Auth> Authenticate(DbWorker& worker, DbReader& reader, const std::string& token, int64_t now,
        bool* replaced = nullptr);
    /// @brief ログアウト（そのトークンの記録を消す）
    void Logout(DbWorker& worker, const std::string& token);
    Result ChangeDisplayName(DbWorker& worker, int64_t accountId, const std::string& displayName, int64_t now);
    /// @brief 削除（パスワードで確かめる）。行は残し、ID・表示名・ハッシュを NULL にして、ログインを全部消す
    Result Delete(DbWorker& worker, DbReader& reader, int64_t accountId, const std::string& password, const std::string& ip, int64_t now);

    /// @brief 自分の情報（/api/me）。強さの行がまだ無いモードは、最初の値と判定中のまま
    struct ModeRating
    {
        int mode = 0;   ///< 0 1対1・1 2対2・2 4人戦
        double mu = MU0;
        double sigma = SIGMA0;
        int64_t matches = 0;
        int64_t wins = 0;
        int64_t placementsLeft = PLACEMENT_MATCHES;
    };
    struct Me
    {
        std::string displayName;
        int64_t createdAt = 0;
        std::string season;              ///< 今のシーズンの名前
        std::vector<ModeRating> modes;   ///< いつも3つ（1対1・2対2・4人戦の順）
    };
    Me LoadMe(Db& db, int64_t accountId);

    /// @brief 参加券の中身（B2c）：表示名・試験用の印・今のシーズンのそのモードの強さ（まだ無ければ最初の値）・期限・乱数。
    ///        署名は呼ぶ側がする。アカウントが無い（削除した）ときは false
    bool MakeJoinTicket(Db& db, int64_t accountId, int mode, int64_t now, JoinTicket& out);

    /// @brief 試験だけ：Argon2id を一番軽い強さで計算する
    void UseFastHashForTests(bool on);
}
