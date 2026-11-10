#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

/**
 * @file Crypto.h
 * @brief 管理者のログインに使う計算：SHA-1・HMAC-SHA1（TOTP 用）、Base32、TOTP（RFC 6238）、
 *        乱数・SHA-256・パスワード（libsodium）。
 *
 *        SHA-1 は TOTP の HMAC のためだけに自分で書く（libsodium に無いため）。HMAC に使う SHA-1 は
 *        今も安全（衝突を作れる弱さは HMAC に効かない）で、ほとんどの認証アプリが SHA-1 だけに対応している。
 */
namespace Crypto
{
    using Bytes = std::vector<uint8_t>;

    /// @brief libsodium を使えるようにする。起動の最初に1回呼ぶ（何度呼んでもよい）。失敗なら false
    bool Init();

    /// @brief SHA-1（RFC 3174）。TOTP の HMAC のためだけに使う
    std::array<uint8_t, 20> Sha1(const void* data, size_t size);
    /// @brief HMAC-SHA1（RFC 2104）
    std::array<uint8_t, 20> HmacSha1(const Bytes& key, const void* msg, size_t size);

    /// @brief Base32（RFC 4648）。TOTP の秘密の値をアプリに打ち込む形。= の詰め物は付けない
    std::string Base32Encode(const Bytes& data);
    /// @brief Base32 を戻す。大文字・小文字・空白・= は無視する。知らない文字があれば false
    bool Base32Decode(const std::string& text, Bytes& out);

    /// @brief 16進の文字列（小文字）
    std::string ToHex(const uint8_t* data, size_t size);
    inline std::string ToHex(const Bytes& b) { return ToHex(b.data(), b.size()); }

    /// @brief 暗号用の乱数（libsodium の randombytes_buf）
    Bytes RandomBytes(size_t n);
    /// @brief SHA-256（libsodium）。トークンや Cookie の値は、これだけを DB に残す
    Bytes Sha256(const std::string& s);
    /// @brief 2つのバイト列が同じか（時間で中身が漏れない比べ方）
    bool SameBytes(const Bytes& a, const Bytes& b);

    // ---------------- TOTP（RFC 6238：30 秒・6 桁・HMAC-SHA1）----------------
    constexpr int TOTP_PERIOD_SEC = 30;
    constexpr int TOTP_DIGITS = 6;
    constexpr size_t TOTP_SECRET_BYTES = 20;   ///< 160 bit（RFC 4226 の勧め）

    /// @brief その時刻の TOTP の番号（UNIX 秒 ÷ 30）
    int64_t TotpStep(int64_t unixMs);
    /// @brief その番号の TOTP のコード（digits 桁）
    uint32_t TotpCode(const Bytes& secret, int64_t step, int digits = TOTP_DIGITS);

    /**
     * @brief 入力されたコードを確かめる。前後1つ（±30 秒）まで受け、lastStep より後の番号だけ通す
     *        （同じコードの使い回しを断る）。通ったら、その番号を matched に入れて true
     */
    bool TotpVerify(const Bytes& secret, const std::string& code, int64_t unixMs, int64_t lastStep, int64_t& matched);

    /// @brief 認証アプリに登録する文字列（QR の中身）。otpauth://totp/…
    std::string TotpUri(const std::string& issuer, const std::string& account, const Bytes& secret);

    // ---------------- パスワード（Argon2id、libsodium の crypto_pwhash_str）----------------
    enum class PwResult { Ok, Mismatch, Busy };

    /**
     * @brief パスワードを Argon2id の文字列にする。fastForTests は試験だけ（一番軽い強さ）。
     *        1回で約 64MB と CPU を使うので、計算は同時に1つまでにする（3 秒待って番が来なければ Busy）
     */
    PwResult PasswordHash(const std::string& password, std::string& out, bool fastForTests = false);
    /// @brief パスワードを確かめる（同時に1つまで）
    PwResult PasswordVerify(const std::string& hash, const std::string& password);

    /// @brief 管理者を作るときの、ランダムなパスワード（見間違えやすい字を除いた 24 文字）
    std::string NewPassword();
}
