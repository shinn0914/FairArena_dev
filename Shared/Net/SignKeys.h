#pragma once
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include "Net/SecureChannel.h"

/**
 * @file SignKeys.h
 * @brief サーバーの署名の鍵（Ed25519）。S で足した。
 *        本番：秘密の半分は EC2 の ~/keys/server_sign.der にだけ置く（openssl で手作業で作る。
 *              リポジトリにもデプロイの台本にも入れない）。公開の半分をここに埋め込む。
 *        開発用：127.0.0.1 につなぐときだけ信じる鍵。ほかの住所のサーバーのふりには使えないので、
 *              秘密の半分（種）もここに置く。手元のサーバー（dev_local.bat・release.bat など）が使う。
 */

 /// @brief 本番の公開鍵。クライアントは、このどれかの署名ならロビーとゲームサーバーを本物と信じる。
 ///        鍵を替えるときは新しい鍵を足したクライアントを先に配り、サーバーを替えてから古い鍵を消す
static constexpr uint8_t PRODUCTION_SIGN_KEYS[][crypto_sign_PUBLICKEYBYTES] =
{
    // 2026-11-02 に EC2 で作った鍵（openssl genpkey -algorithm ed25519）
    {
        0xdc, 0x64, 0xee, 0x5d, 0x24, 0x7f, 0xce, 0x1c, 0x2b, 0xcd, 0xed, 0x9d, 0xd6, 0x77, 0x98, 0x1d,
        0xc3, 0x6e, 0x22, 0xb4, 0x56, 0xa5, 0xc8, 0xb9, 0x41, 0xfe, 0x88, 0x24, 0x25, 0xaa, 0x0e, 0x18,
    },
};
static constexpr size_t PRODUCTION_SIGN_KEY_COUNT = sizeof(PRODUCTION_SIGN_KEYS) / sizeof(PRODUCTION_SIGN_KEYS[0]);

/// @brief 開発用の鍵の種（秘密の半分）と公開の半分
static constexpr uint8_t DEV_SIGN_SEED[crypto_sign_SEEDBYTES] =
{
    0xa3, 0x23, 0xe1, 0xec, 0x07, 0x48, 0x8c, 0x9a, 0xf5, 0xca, 0x21, 0x93, 0xab, 0xc5, 0x96, 0x67,
    0xb0, 0x7c, 0xe5, 0x48, 0x21, 0x0b, 0xad, 0x8d, 0xff, 0x63, 0xc3, 0x6d, 0x88, 0x33, 0x0e, 0xec,
};
static constexpr uint8_t DEV_SIGN_PUBLIC_KEY[crypto_sign_PUBLICKEYBYTES] =
{
    0x4d, 0xfa, 0xc2, 0xf2, 0x79, 0xe0, 0x80, 0xcf, 0x64, 0x33, 0xca, 0x66, 0xae, 0x51, 0xf7, 0xad,
    0xb1, 0x30, 0x4b, 0x62, 0x6f, 0x4f, 0xc5, 0x01, 0xa0, 0x43, 0x89, 0x6f, 0xb2, 0xbd, 0x95, 0xf9,
};

/// @brief openssl genpkey -algorithm ed25519 -outform DER が書く形（PKCS#8）。この16バイトの後に種が続く
static constexpr uint8_t ED25519_PKCS8_PREFIX[16] =
{
    0x30, 0x2e, 0x02, 0x01, 0x00, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20,
};

/// @brief 種から鍵の組を作る
inline bool SignKeyFromSeed(const uint8_t* seed, SignKeyPair& out)
{
    if (sodium_init() < 0) return false;
    return crypto_sign_seed_keypair(out.publicKey, out.secretKey, seed) == 0;
}

/// @brief openssl の PKCS#8（DER、48バイト）の中身から鍵の組を作る
inline bool SignKeyFromPkcs8(const uint8_t* der, size_t size, SignKeyPair& out)
{
    if (size != sizeof(ED25519_PKCS8_PREFIX) + crypto_sign_SEEDBYTES) return false;
    if (std::memcmp(der, ED25519_PKCS8_PREFIX, sizeof(ED25519_PKCS8_PREFIX)) != 0) return false;
    return SignKeyFromSeed(der + sizeof(ED25519_PKCS8_PREFIX), out);
}

/// @brief 公開鍵の先頭8バイトを16進で（ログで、どの鍵を使っているかを見分けるため）
inline std::string SignKeyFingerprint(const uint8_t* publicKey)
{
    char s[17];
    for (int i = 0; i < 8; ++i) std::snprintf(s + i * 2, 3, "%02x", publicKey[i]);
    return s;
}

/**
 * @brief サーバーが使う署名の鍵を決める。
 *        --sign-key=<ファイル> があればそれ。無ければ、Linux（EC2）は ~/keys/server_sign.der があればそれ、
 *        どちらも無ければ開発用の鍵（127.0.0.1 からつなぐクライアントしか信じない）。
 * @param path    --sign-key の値（無ければ空）
 * @param out     鍵の組
 * @param message ログに出す説明（失敗したときは理由）
 * @return ファイルが読めない・形が違うときは false（サーバーは起動をやめる）
 */
inline bool ChooseServerSignKey(std::string path, SignKeyPair& out, std::string& message)
{
    bool required = !path.empty();
#ifndef _WIN32
    if (path.empty())
        if (const char* home = std::getenv("HOME")) path = std::string(home) + "/keys/server_sign.der";
#endif
    if (!path.empty())
    {
        std::ifstream f(path, std::ios::binary);
        if (f)
        {
            uint8_t der[64];
            f.read((char*)der, sizeof(der));
            const size_t n = (size_t)f.gcount();
            const bool ok = SignKeyFromPkcs8(der, n, out);
            sodium_memzero(der, sizeof(der));
            message = ok ? "本番の鍵 " + path : "鍵のファイルの形が違います（openssl の ed25519 の DER）: " + path;
            return ok;
        }
        if (required)
        {
            message = "鍵のファイルを開けません: " + path;
            return false;
        }
    }
    if (!SignKeyFromSeed(DEV_SIGN_SEED, out))
    {
        message = "libsodium を初期化できません";
        return false;
    }
    message = "開発用の鍵（127.0.0.1 からつなぐクライアントしか信じません）";
    return true;
}

/**
 * @brief クライアントが信じる公開鍵を並べる。本番の鍵と、127.0.0.1 のサーバーなら開発用の鍵
 * @param loopback つなぐ先が 127.x.x.x か
 * @return 並べた数
 */
inline size_t CollectTrustedSignKeys(bool loopback, uint8_t(*out)[crypto_sign_PUBLICKEYBYTES], size_t max)
{
    size_t n = 0;
    for (size_t i = 0; i < PRODUCTION_SIGN_KEY_COUNT && n < max; ++i)
        std::memcpy(out[n++], PRODUCTION_SIGN_KEYS[i], crypto_sign_PUBLICKEYBYTES);
    if (loopback && n < max) std::memcpy(out[n++], DEV_SIGN_PUBLIC_KEY, crypto_sign_PUBLICKEYBYTES);
    return n;
}

/// @brief 信じる鍵の数の上限（本番の2つ＋開発用）
static constexpr size_t MAX_TRUSTED_SIGN_KEYS = 3;