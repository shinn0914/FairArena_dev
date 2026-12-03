#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include "Net/SignKeys.h"   // Ed25519 の鍵の組（SignKeyPair）と、openssl の鍵のファイルの読み方

/**
 * @file JoinTicket.h
 * @brief 参加券（B2c。ランク設計 v8 の 12a と、B2 の決めごと B-2b）。
 *        ログインしたプレイヤーが並ぶたびに、ランクサーバーの /api/join-ticket（HTTPS）でもらう一度きりの券。
 *        中身（アカウント・モード・強さ・表示名・期限・乱数）に、ランクサーバーが Ed25519 で署名する。
 *        クライアントは中身を読まず、JoinQueue の後ろにそのまま付けてロビーへ送る（ロビーとは暗号化した UDP）。
 *        ロビーは公開鍵で署名を確かめ、期限とモードを見て、使った券の乱数を覚えて2回目を断る。
 *        ロビーはランクサーバーに聞かずに済むので、1本のループのまま止まらない。
 *
 *        本番：秘密の半分は EC2 の /etc/fairarena/ticket_sign.der にだけ置く（openssl で手作業で作る。fairrank だけが読める）。
 *        開発用：手元の Windows のロビーだけが信じる鍵。秘密の半分（種）もここに置く。EC2（Linux）のロビーは信じない。
 */

static constexpr size_t  JOIN_TICKET_NAME = 16;              ///< 表示名の長さの上限（英数字と _、3〜16文字）
static constexpr int64_t JOIN_TICKET_LIFE_MS = 30 * 1000;    ///< 券の期限（もらってから並ぶまで）
static constexpr uint8_t JOIN_TICKET_FORMAT = 1;             ///< 券の形の版。形を変えたら上げる
static constexpr uint8_t TICKET_TEST = 1;                    ///< JoinTicketBody::flags：試験用アカウント（B-5a）

#pragma pack(push, 1)

/// @brief 券の中身（署名する範囲）
struct JoinTicketBody
{
    uint8_t  format = JOIN_TICKET_FORMAT;
    uint8_t  mode = 0;                     ///< GameMode。並ぶモードと違えば使えない
    uint8_t  flags = 0;                    ///< TICKET_TEST
    uint8_t  pad = 0;
    int64_t  accountId = 0;
    int64_t  expiresMs = 0;                ///< 期限（UNIX ミリ秒）
    float    mu = 0.0f;                    ///< そのモードの強さの見込み（強さによる組み合わせ、B2e で使う）
    float    sigma = 0.0f;
    char     name[JOIN_TICKET_NAME] = {};  ///< 表示名（ASCII。終わりの 0 は無くてもよい）
    uint8_t  nonce[16] = {};               ///< 乱数。ロビーが覚えて、同じ券の2回目を断る
};

/// @brief 券（中身と署名）
struct JoinTicket
{
    JoinTicketBody body;
    uint8_t sig[crypto_sign_BYTES] = {};
};

#pragma pack(pop)

static_assert(sizeof(JoinTicket) == 124, "JoinTicket の大きさが変わった（クライアント・ロビー・ランクサーバーで合わせる）");

/// @brief 開発用の鍵の種（秘密の半分）と公開の半分（2026-11-29 に作った。手元のランクサーバーとロビーだけが使う）
static constexpr uint8_t DEV_TICKET_SEED[crypto_sign_SEEDBYTES] =
{
    0xbd, 0x0f, 0x36, 0x6a, 0x43, 0xde, 0xea, 0x4e, 0x43, 0xbf, 0x79, 0x4f, 0xad, 0x6d, 0x23, 0x9a,
    0xef, 0x42, 0xf1, 0x85, 0x5d, 0x94, 0x37, 0x02, 0xb4, 0x80, 0xb4, 0x23, 0x72, 0xab, 0x68, 0x92,
};
static constexpr uint8_t DEV_TICKET_PUBLIC_KEY[crypto_sign_PUBLICKEYBYTES] =
{
    0xfe, 0x14, 0x0d, 0x12, 0x7c, 0xb8, 0xe3, 0x06, 0xb9, 0x0e, 0x94, 0x3f, 0x40, 0xfb, 0x7e, 0xeb,
    0xb7, 0x65, 0x3c, 0xc4, 0xc9, 0x4b, 0xe6, 0xa8, 0x90, 0x28, 0x54, 0x84, 0xc9, 0x39, 0x5f, 0xcd,
};

/// @brief 券に署名する（ランクサーバー）
inline void SignJoinTicket(JoinTicket& t, const SignKeyPair& key)
{
    crypto_sign_detached(t.sig, nullptr, (const uint8_t*)&t.body, sizeof(t.body), key.secretKey);
}

/// @brief 券の署名を、この公開鍵で確かめる（ロビー）
inline bool VerifyJoinTicket(const JoinTicket& t, const uint8_t* publicKey)
{
    return crypto_sign_verify_detached(t.sig, (const uint8_t*)&t.body, sizeof(t.body), publicKey) == 0;
}

static_assert(JOIN_TICKET_NAME == PLAYER_NAME_MAX, "参加券の表示名と、並び券・予約・名前の一覧の表示名の長さをそろえる");

/// @brief 本番の公開鍵（2026-11-29 に EC2 で作った鍵）。ロビーは、このどれかの署名なら券を本物と信じる。
///        鍵を替えるときは、新しい鍵を足したロビーを先に入れ、ランクサーバーの鍵を替えてから古い鍵を消す
static constexpr uint8_t PRODUCTION_TICKET_KEYS[][crypto_sign_PUBLICKEYBYTES] =
{
    {
        0x8c, 0x4f, 0x59, 0x94, 0xde, 0xe1, 0xb2, 0xcd, 0x11, 0x42, 0xf6, 0x5e, 0xd5, 0x6d, 0xd9, 0x41,
        0xb6, 0xe6, 0x21, 0x4c, 0x7c, 0xbe, 0x4f, 0xd1, 0x30, 0x7e, 0x79, 0x32, 0xa1, 0xce, 0x6e, 0xc5,
    },
};
static constexpr size_t PRODUCTION_TICKET_KEY_COUNT = sizeof(PRODUCTION_TICKET_KEYS) / sizeof(PRODUCTION_TICKET_KEYS[0]);

/// @brief ロビーが信じる券の鍵の数の上限（本番の2つ＋開発用）
static constexpr size_t MAX_TRUSTED_TICKET_KEYS = 3;

/// @brief ロビーが信じる公開鍵を並べる。本番の鍵と、Windows（手元）なら開発用の鍵。EC2（Linux）は開発用を信じない
inline size_t CollectTrustedTicketKeys(uint8_t(*out)[crypto_sign_PUBLICKEYBYTES], size_t max)
{
    size_t n = 0;
    for (size_t i = 0; i < PRODUCTION_TICKET_KEY_COUNT && n < max; ++i)
        std::memcpy(out[n++], PRODUCTION_TICKET_KEYS[i], crypto_sign_PUBLICKEYBYTES);
#ifdef _WIN32
    if (n < max) std::memcpy(out[n++], DEV_TICKET_PUBLIC_KEY, crypto_sign_PUBLICKEYBYTES);
#endif
    return n;
}

/**
 * @brief 券を確かめる（ロビー）：署名・形の版・モード・期限・アカウント。使った券（乱数）の2回目は呼ぶ側が見る。
 * @return 通れば nullptr。だめなら理由（ログに出す）。だめな券の人はゲストとして並ぶ
 */
inline const char* CheckJoinTicket(const JoinTicket& t, uint8_t mode, int64_t nowMs,
    const uint8_t(*keys)[crypto_sign_PUBLICKEYBYTES], size_t keyCount)
{
    bool signedOk = false;
    for (size_t i = 0; i < keyCount && !signedOk; ++i) signedOk = VerifyJoinTicket(t, keys[i]);
    if (!signedOk) return "署名が合いません";
    if (t.body.format != JOIN_TICKET_FORMAT) return "知らない形の版です";
    if (t.body.mode != mode) return "ほかのモードの券です";
    if (t.body.expiresMs <= nowMs) return "期限が切れています";
    if (t.body.accountId <= 0) return "アカウントがありません";
    return nullptr;
}

/**
 * @brief ランクサーバーが使う、券の署名の鍵を決める。
 *        --ticket-key=<ファイル> があればそれ。無ければ、Linux（EC2）は /etc/fairarena/ticket_sign.der、
 *        Windows（手元）は開発用の鍵。EC2 で鍵のファイルが無いときは、開発用の鍵には戻らない（種が公開されているため）。
 * @param path    --ticket-key の値（無ければ空）
 * @param out     鍵の組
 * @param message ログに出す説明（無いときは理由）
 * @return 鍵がある。false なら参加券を出さない（ログインした人もゲストとして並ぶ）
 */
inline bool ChooseTicketSignKey(std::string path, SignKeyPair& out, std::string& message)
{
#ifdef _WIN32
    if (path.empty())
    {
        if (!SignKeyFromSeed(DEV_TICKET_SEED, out)) { message = "libsodium を初期化できません"; return false; }
        message = "開発用の鍵（手元の Windows のロビーだけが信じます）";
        return true;
    }
#else
    if (path.empty()) path = "/etc/fairarena/ticket_sign.der";
#endif
    std::ifstream f(path, std::ios::binary);
    if (!f)
    {
        message = "鍵のファイルを開けません（参加券を出しません）: " + path;
        return false;
    }
    uint8_t der[64];
    f.read((char*)der, sizeof(der));
    const size_t n = (size_t)f.gcount();
    const bool ok = SignKeyFromPkcs8(der, n, out);
    sodium_memzero(der, sizeof(der));
    message = ok ? "本番の鍵 " + path + "（公開鍵 " + SignKeyFingerprint(out.publicKey) + "…）"
        : "鍵のファイルの形が違います（openssl の ed25519 の DER。参加券を出しません）: " + path;
    return ok;
}
