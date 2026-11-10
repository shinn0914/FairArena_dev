#include "AdminAuth.h"
#include "Crypto.h"
#include "Qr.h"
#include "../GameServerTests/TestCheck.h"
#include <cstring>

/**
 * @file CryptoTests.cpp
 * @brief 管理者のログインに使う計算の自己試験。値は RFC に載っている試験用の値と比べる。
 */
namespace CryptoTest
{
    using Test::Result;
    using Test::Check;

    std::string Hex20(const std::array<uint8_t, 20>& a) { return Crypto::ToHex(a.data(), a.size()); }
    Crypto::Bytes B(const char* s) { return Crypto::Bytes((const uint8_t*)s, (const uint8_t*)s + std::strlen(s)); }

    /// @brief SHA-1（RFC 3174）と HMAC-SHA1（RFC 2202）
    void TestSha1Hmac(Result& r)
    {
        Check(r, Hex20(Crypto::Sha1("abc", 3)) == "a9993e364706816aba3e25717850c26c9cd0d89d", "crypto: SHA-1(\"abc\") が RFC 3174 の値");
        Check(r, Hex20(Crypto::Sha1("", 0)) == "da39a3ee5e6b4b0d3255bfef95601890afd80709", "crypto: 空の SHA-1 が知られた値");
        const char* m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";   // 56 バイト：詰め物で2ブロックになる
        Check(r, Hex20(Crypto::Sha1(m, std::strlen(m))) == "84983e441c3bd26ebaae4aa1f95129e5e54670f1", "crypto: SHA-1（2ブロック）が RFC 3174 の値");

        const Crypto::Bytes k1(20, 0x0b);
        Check(r, Hex20(Crypto::HmacSha1(k1, "Hi There", 8)) == "b617318655057264e28bc0b6fb378c8ef146be00", "crypto: HMAC-SHA1 が RFC 2202 の例1");
        const char* d2 = "what do ya want for nothing?";
        Check(r, Hex20(Crypto::HmacSha1(B("Jefe"), d2, std::strlen(d2))) == "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79", "crypto: HMAC-SHA1 が RFC 2202 の例2");
        const Crypto::Bytes k6(80, 0xaa);   // ブロック（64）より長い鍵は先に SHA-1 にする
        const char* d6 = "Test Using Larger Than Block-Size Key - Hash Key First";
        Check(r, Hex20(Crypto::HmacSha1(k6, d6, std::strlen(d6))) == "aa4ae5e15272d00e95705637ce8a3b55ed402112", "crypto: 長い鍵の HMAC-SHA1 が RFC 2202 の例6");
    }

    /// @brief TOTP（RFC 6238 の付録 B、SHA-1）と、確かめ方（前後1つ・使い回しを断る）
    void TestTotp(Result& r)
    {
        const Crypto::Bytes seed = B("12345678901234567890");
        struct V { int64_t t; uint32_t code; };
        const V vs[] = { { 59, 94287082 }, { 1111111109, 7081804 }, { 1111111111, 14050471 },
                         { 1234567890, 89005924 }, { 2000000000, 69279037 }, { 20000000000LL, 65353130 } };
        bool all = true;
        for (const V& v : vs)
            if (Crypto::TotpCode(seed, Crypto::TotpStep(v.t * 1000), 8) != v.code) all = false;
        Check(r, all, "totp: RFC 6238 の付録 B（SHA-1・8 桁）の6つの値と同じ");

        const int64_t ms = 1111111111LL * 1000;
        const int64_t step = Crypto::TotpStep(ms);
        auto code = [&](int64_t s) { char b[8]; std::snprintf(b, sizeof(b), "%06u", Crypto::TotpCode(seed, s)); return std::string(b); };
        int64_t matched = 0;
        Check(r, Crypto::TotpVerify(seed, code(step), ms, 0, matched) && matched == step, "totp: 今のコードが通り、その番号が分かる");
        Check(r, Crypto::TotpVerify(seed, code(step - 1), ms, 0, matched) && Crypto::TotpVerify(seed, code(step + 1), ms, 0, matched),
            "totp: 前後1つ（±30 秒）のコードも通る（時計のずれ）");
        Check(r, !Crypto::TotpVerify(seed, code(step + 2), ms, 0, matched) && !Crypto::TotpVerify(seed, code(step - 2), ms, 0, matched),
            "totp: 2つ以上ずれたコードは通らない");
        Check(r, !Crypto::TotpVerify(seed, code(step), ms, step, matched), "totp: もう使った番号のコードは通らない（使い回しを断る）");
        Check(r, !Crypto::TotpVerify(seed, "12345a", ms, 0, matched) && !Crypto::TotpVerify(seed, "1234567", ms, 0, matched),
            "totp: 6桁の数字でなければ通らない");

        const std::string uri = Crypto::TotpUri("FAIR ARENA", "admin", seed);
        Check(r, uri.rfind("otpauth://totp/FAIR%20ARENA:admin?secret=", 0) == 0 &&
            uri.find("secret=" + Crypto::Base32Encode(seed)) != std::string::npos && uri.find("issuer=FAIR%20ARENA") != std::string::npos,
            "totp: 認証アプリに登録する文字列（otpauth://）の形");
    }

    /// @brief Base32（RFC 4648）・16進・指紋の形
    void TestEncoding(Result& r)
    {
        Check(r, Crypto::Base32Encode(B("foobar")) == "MZXW6YTBOI" && Crypto::Base32Encode(B("f")) == "MY" && Crypto::Base32Encode({}).empty(),
            "base32: RFC 4648 の例（= は付けない）");
        Crypto::Bytes out;
        Check(r, Crypto::Base32Decode("mzxw 6ytb oi==", out) && out == B("foobar"), "base32: 小文字・空白・= があっても戻せる");
        Check(r, !Crypto::Base32Decode("MZ1W", out), "base32: 知らない文字（1）があれば false");

        const std::string colon = "AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD";
        Check(r, AdminAuth::NormalizeFingerprint(colon) == "aabbccddeeff00112233445566778899aabbccdd",
            "fingerprint: 大文字と : の指紋を、nginx と同じ小文字の 40 文字にそろえる");
        Check(r, AdminAuth::NormalizeFingerprint("abc").empty() && AdminAuth::NormalizeFingerprint(std::string(40, 'g')).empty(),
            "fingerprint: 長さや字の違う指紋は空（使わない）");
        Check(r, AdminAuth::ValidName("admin_1.x-y") && !AdminAuth::ValidName("") && !AdminAuth::ValidName("a b") &&
            !AdminAuth::ValidName(std::string(33, 'a')), "name: 名前は 1〜32 文字の英数字と _ . -");
    }

    /// @brief 乱数・パスワード・QR
    void TestRandomPasswordQr(Result& r)
    {
        Check(r, Crypto::RandomBytes(32).size() == 32 && Crypto::RandomBytes(16) != Crypto::RandomBytes(16), "random: 決めた長さで、毎回違う");
        const std::string p1 = Crypto::NewPassword(), p2 = Crypto::NewPassword();
        Check(r, p1.size() == 24 && p1 != p2 && p1.find_first_of("0O1lI") == std::string::npos,
            "password: 作るパスワードは 24 文字で、見間違えやすい字を使わない");

        std::string h;
        const bool made = Crypto::PasswordHash("正しいパスワード", h, true) == Crypto::PwResult::Ok;
        Check(r, made && h.rfind("$argon2id$", 0) == 0, "password: Argon2id の文字列になる");
        Check(r, Crypto::PasswordVerify(h, "正しいパスワード") == Crypto::PwResult::Ok &&
            Crypto::PasswordVerify(h, "違うパスワード") == Crypto::PwResult::Mismatch &&
            Crypto::PasswordVerify("", "x") == Crypto::PwResult::Mismatch, "password: 合っていれば Ok、違えば Mismatch（空の文字列も Mismatch）");
        Check(r, Crypto::SameBytes(Crypto::Sha256("a"), Crypto::Sha256("a")) && !Crypto::SameBytes(Crypto::Sha256("a"), Crypto::Sha256("b")) &&
            Crypto::Sha256("abc").size() == 32, "sha256: 同じ文字なら同じ、違えば違う（32 バイト）");

        const std::string qr = Qr::ToText(Crypto::TotpUri("FAIR ARENA", "admin", Crypto::RandomBytes(20)));
        int lines = 0;
        for (char c : qr) if (c == '\n') ++lines;
        Check(r, !qr.empty() && lines >= 10 && lines <= 60, "qr: TOTP の登録の文字列を、端末に描ける QR にできる");
    }
}

void RunCryptoTests(Test::Result& r)
{
    CryptoTest::TestSha1Hmac(r);
    CryptoTest::TestTotp(r);
    CryptoTest::TestEncoding(r);
    CryptoTest::TestRandomPasswordQr(r);
}