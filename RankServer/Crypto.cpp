/**
 * @file Crypto.cpp
 * @brief 管理者のログインに使う計算。
 */
#include "Crypto.h"
#if defined(_WIN32) && !defined(SODIUM_STATIC)
#define SODIUM_STATIC 1   // Windows は静的ライブラリ（Shared の SecureChannel.h と同じ）
#endif
#include <sodium.h>
#include <chrono>
#include <cstring>
#include <mutex>

namespace
{
    inline uint32_t Rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

    /// @brief パスワードの計算を同時に1つまでにする鍵（3 秒待って取れなければ Busy）
    std::timed_mutex g_pwGate;
}

bool Crypto::Init()
{
    return sodium_init() >= 0;   // 0＝初めて、1＝もう済んでいる
}

std::array<uint8_t, 20> Crypto::Sha1(const void* data, size_t size)
{
    uint32_t h[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };

    // 詰め物：0x80、0 を並べて、最後の 8 バイトに元の長さ（ビット、大きい桁から）
    std::vector<uint8_t> m((const uint8_t*)data, (const uint8_t*)data + size);
    const uint64_t bits = (uint64_t)size * 8;
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 7; i >= 0; --i) m.push_back((uint8_t)(bits >> (i * 8)));

    for (size_t off = 0; off < m.size(); off += 64)
    {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = ((uint32_t)m[off + i * 4] << 24) | ((uint32_t)m[off + i * 4 + 1] << 16) |
            ((uint32_t)m[off + i * 4 + 2] << 8) | (uint32_t)m[off + i * 4 + 3];
        for (int i = 16; i < 80; ++i) w[i] = Rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i)
        {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d);          k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d;                   k = 0xCA62C1D6u; }
            const uint32_t t = Rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = Rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }

    std::array<uint8_t, 20> out{};
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = (uint8_t)(h[i] >> (24 - j * 8));
    return out;
}

std::array<uint8_t, 20> Crypto::HmacSha1(const Bytes& key, const void* msg, size_t size)
{
    // 鍵がブロック（64 バイト）より長ければ、先に SHA-1 にする
    uint8_t k[64] = {};
    if (key.size() > 64)
    {
        const auto kh = Sha1(key.data(), key.size());
        std::memcpy(k, kh.data(), kh.size());
    }
    else if (!key.empty())
    {
        std::memcpy(k, key.data(), key.size());
    }

    std::vector<uint8_t> inner(64 + size);
    for (int i = 0; i < 64; ++i) inner[i] = k[i] ^ 0x36;
    if (size) std::memcpy(inner.data() + 64, msg, size);
    const auto ih = Sha1(inner.data(), inner.size());

    uint8_t outer[64 + 20];
    for (int i = 0; i < 64; ++i) outer[i] = k[i] ^ 0x5c;
    std::memcpy(outer + 64, ih.data(), ih.size());
    sodium_memzero(k, sizeof(k));
    return Sha1(outer, sizeof(outer));
}

std::string Crypto::Base32Encode(const Bytes& data)
{
    static const char* ABC = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    std::string out;
    uint32_t buf = 0;
    int bits = 0;
    for (uint8_t b : data)
    {
        buf = (buf << 8) | b;
        bits += 8;
        while (bits >= 5)
        {
            out.push_back(ABC[(buf >> (bits - 5)) & 31]);
            bits -= 5;
        }
    }
    if (bits > 0) out.push_back(ABC[(buf << (5 - bits)) & 31]);
    return out;
}

bool Crypto::Base32Decode(const std::string& text, Bytes& out)
{
    out.clear();
    uint32_t buf = 0;
    int bits = 0;
    for (char ch : text)
    {
        if (ch == '=' || ch == ' ' || ch == '-') continue;
        int v;
        if (ch >= 'A' && ch <= 'Z') v = ch - 'A';
        else if (ch >= 'a' && ch <= 'z') v = ch - 'a';
        else if (ch >= '2' && ch <= '7') v = ch - '2' + 26;
        else return false;
        buf = (buf << 5) | (uint32_t)v;
        bits += 5;
        if (bits >= 8)
        {
            out.push_back((uint8_t)(buf >> (bits - 8)));
            bits -= 8;
        }
    }
    return true;
}

std::string Crypto::ToHex(const uint8_t* data, size_t size)
{
    static const char* H = "0123456789abcdef";
    std::string s;
    s.reserve(size * 2);
    for (size_t i = 0; i < size; ++i)
    {
        s.push_back(H[data[i] >> 4]);
        s.push_back(H[data[i] & 15]);
    }
    return s;
}

Crypto::Bytes Crypto::RandomBytes(size_t n)
{
    Bytes b(n);
    if (n) randombytes_buf(b.data(), n);
    return b;
}

Crypto::Bytes Crypto::Sha256(const std::string& s)
{
    Bytes out(crypto_hash_sha256_BYTES);
    crypto_hash_sha256(out.data(), (const unsigned char*)s.data(), (unsigned long long)s.size());
    return out;
}

bool Crypto::SameBytes(const Bytes& a, const Bytes& b)
{
    return a.size() == b.size() && (a.empty() || sodium_memcmp(a.data(), b.data(), a.size()) == 0);
}

int64_t Crypto::TotpStep(int64_t unixMs)
{
    return (unixMs / 1000) / TOTP_PERIOD_SEC;
}

uint32_t Crypto::TotpCode(const Bytes& secret, int64_t step, int digits)
{
    uint8_t msg[8];
    for (int i = 7; i >= 0; --i) { msg[i] = (uint8_t)(step & 0xff); step >>= 8; }
    const auto h = HmacSha1(secret, msg, sizeof(msg));
    // 動的な切り出し（RFC 4226 5.3）：最後のバイトの下4ビットの位置から 4 バイト、最上位ビットは捨てる
    const int off = h[19] & 0x0f;
    const uint32_t bin = ((uint32_t)(h[off] & 0x7f) << 24) | ((uint32_t)h[off + 1] << 16) |
        ((uint32_t)h[off + 2] << 8) | (uint32_t)h[off + 3];
    uint32_t mod = 1;
    for (int i = 0; i < digits; ++i) mod *= 10;
    return bin % mod;
}

bool Crypto::TotpVerify(const Bytes& secret, const std::string& code, int64_t unixMs, int64_t lastStep, int64_t& matched)
{
    if (code.size() != (size_t)TOTP_DIGITS) return false;
    uint32_t want = 0;
    for (char ch : code)
    {
        if (ch < '0' || ch > '9') return false;
        want = want * 10 + (uint32_t)(ch - '0');
    }
    const int64_t now = TotpStep(unixMs);
    for (int64_t s = now - 1; s <= now + 1; ++s)   // 時計のずれを前後1つ（±30 秒）まで受ける
    {
        if (s <= lastStep) continue;               // もう使った番号（同じコードの使い回し）は通さない
        if (TotpCode(secret, s) == want)
        {
            matched = s;
            return true;
        }
    }
    return false;
}

std::string Crypto::TotpUri(const std::string& issuer, const std::string& account, const Bytes& secret)
{
    // 名前の中の、URL で特別な意味のある文字を %XX にする
    auto enc = [](const std::string& s) {
        static const char* H = "0123456789ABCDEF";
        std::string o;
        for (unsigned char c : s)
        {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_')
                o.push_back((char)c);
            else { o.push_back('%'); o.push_back(H[c >> 4]); o.push_back(H[c & 15]); }
        }
        return o;
        };
    return "otpauth://totp/" + enc(issuer) + ":" + enc(account) + "?secret=" + Base32Encode(secret) +
        "&issuer=" + enc(issuer) + "&algorithm=SHA1&digits=6&period=30";
}

Crypto::PwResult Crypto::PasswordHash(const std::string& password, std::string& out, bool fastForTests)
{
    std::unique_lock<std::timed_mutex> lk(g_pwGate, std::chrono::seconds(3));
    if (!lk.owns_lock()) return PwResult::Busy;
    char buf[crypto_pwhash_STRBYTES];
    const unsigned long long ops = fastForTests ? crypto_pwhash_OPSLIMIT_MIN : crypto_pwhash_OPSLIMIT_INTERACTIVE;
    const size_t mem = fastForTests ? crypto_pwhash_MEMLIMIT_MIN : crypto_pwhash_MEMLIMIT_INTERACTIVE;
    if (crypto_pwhash_str(buf, password.data(), (unsigned long long)password.size(), ops, mem) != 0)
        return PwResult::Busy;   // メモリが取れなかった
    out = buf;
    return PwResult::Ok;
}

Crypto::PwResult Crypto::PasswordVerify(const std::string& hash, const std::string& password)
{
    std::unique_lock<std::timed_mutex> lk(g_pwGate, std::chrono::seconds(3));
    if (!lk.owns_lock()) return PwResult::Busy;
    if (hash.empty() || hash.size() >= crypto_pwhash_STRBYTES) return PwResult::Mismatch;
    return crypto_pwhash_str_verify(hash.c_str(), password.data(), (unsigned long long)password.size()) == 0
        ? PwResult::Ok : PwResult::Mismatch;
}

std::string Crypto::NewPassword()
{
    // 0・O・1・l・I は見間違えやすいので使わない
    static const char* ABC = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
    const uint32_t n = (uint32_t)std::strlen(ABC);
    std::string s;
    for (int i = 0; i < 24; ++i) s.push_back(ABC[randombytes_uniform(n)]);
    return s;
}