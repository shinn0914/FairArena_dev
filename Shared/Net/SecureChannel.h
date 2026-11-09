#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <bitset>
#if defined(_WIN32) && !defined(SODIUM_STATIC)
#define SODIUM_STATIC 1   // Windows は静的ライブラリ（tools/build_libsodium.ps1）。DLL の読み込みにしない
#endif
#include <sodium.h>
#include "Net/Packets.h"   // PROTOCOL_VERSION

/**
 * @file SecureChannel.h
 * @brief 試合の通信の暗号化（S、通信の版5）。ロビーとゲームサーバーとの ENet のパケットの中身を包む。
 *
 *        握手：クライアントが使い捨ての公開鍵（X25519）を送る。サーバーも使い捨ての鍵を作り、
 *              2つの公開鍵に長く使う鍵（Ed25519）で署名して返す。クライアントはゲームに埋め込んだ
 *              公開鍵で署名を確かめる（TLS 1.3 のサーバーの確かめ方と同じ考え方）。
 *              両方が crypto_kx で行き用と帰り用の鍵を作り、使い捨ての秘密の鍵はすぐ消す。
 *              後でサーバーの長く使う鍵が漏れても、録られていた試合は読めない（前方秘匿）。
 *        包み方：[番号 8B][暗号文][改ざん検出の印 16B]。ChaCha20-Poly1305（IETF）で、nonce は 0 を 4B ＋ 番号。
 *              番号は向きごとに数える。ENet の信頼パケットは順番どおりに1回だけ届くので、最上位ビットを
 *              立てた別の数え方にして「前より大きいか」だけを見る。信頼しないパケットは落ちたり順番が
 *              入れ替わったりするので、届いた一番大きい番号と手前256個の印（窓）で送り直しを断る
 *              （WireGuard・netcode.io と同じ）。窓は印が合ってから進める（偽のパケットで進めさせない）。
 *        ENet の頭（接続・確認・切断の命令）は包まない。
 */

 /// @brief 握手のパケットの種類（先頭1バイト）。マッチングとゲームのパケットの種類と重ならない値
enum class SecurePacketType : uint8_t
{
    ClientHello = 0xF0,   ///< クライアント → サーバー：版と使い捨ての公開鍵
    ServerHello = 0xF1,   ///< サーバー → クライアント：使い捨ての公開鍵と署名
};

#pragma pack(push, 1)
/// @brief 握手1。接続したらすぐ、暗号化せずに送る
struct ClientHelloPacket
{
    SecurePacketType type = SecurePacketType::ClientHello;
    uint16_t version = PROTOCOL_VERSION;   ///< 種類の直後（版を持つほかのパケットと同じ位置）
    uint8_t  publicKey[crypto_kx_PUBLICKEYBYTES];
};

/// @brief 握手2。サーバーが暗号化せずに返す。この後はどちらの向きも包んだパケットだけ
struct ServerHelloPacket
{
    SecurePacketType type = SecurePacketType::ServerHello;
    uint16_t version = PROTOCOL_VERSION;
    uint8_t  publicKey[crypto_kx_PUBLICKEYBYTES];
    uint8_t  signature[crypto_sign_BYTES];   ///< 決まった文字列・版・2つの公開鍵を並べたものへの署名
};
#pragma pack(pop)

/// @brief 包むと増える大きさ（番号 8B ＋ 改ざん検出の印 16B）
static constexpr size_t SEAL_OVERHEAD = 8 + crypto_aead_chacha20poly1305_ietf_ABYTES;
/// @brief 包める中身の上限。いちばん大きい MapData でも 500B ほど
static constexpr size_t SEAL_MAX_PLAIN = 1024;

/// @brief サーバーの長く使う署名の鍵（Ed25519）
struct SignKeyPair
{
    uint8_t publicKey[crypto_sign_PUBLICKEYBYTES] = {};
    uint8_t secretKey[crypto_sign_SECRETKEYBYTES] = {};
};

class SecureChannel
{
public:
    /// @brief 握手を受けた結果
    enum class HelloResult { Ok, BadVersion, Malformed, BadSignature };
    /// @brief 受け取ったパケットをほどいた結果。Ok 以外は捨てる
    enum class OpenResult { Ok, Malformed, BadTag, Replay, TooOld };

    SecureChannel() = default;
    ~SecureChannel() { Reset(); }
    SecureChannel(const SecureChannel&) = delete;
    SecureChannel& operator=(const SecureChannel&) = delete;

    /// @brief 鍵を消して、握手の前に戻す（接続ごとに作り直す）
    void Reset()
    {
        sodium_memzero(ephSecret, sizeof(ephSecret));
        sodium_memzero(rxKey, sizeof(rxKey));
        sodium_memzero(txKey, sizeof(txKey));
        std::memset(ephPublic, 0, sizeof(ephPublic));
        secure = begun = haveUnreliable = serverSide = false;
        sendReliable = sendUnreliable = recvReliableNext = recvHighest = 0;
        window.reset();
    }

    /// @brief 握手が済み、包んだパケットをやり取りできるか
    bool IsSecure() const { return secure; }

    // ===== クライアント =====

    /// @brief 使い捨ての鍵を作り、握手1を作る
    bool BeginClient(ClientHelloPacket& out)
    {
        Reset();
        if (sodium_init() < 0) return false;
        crypto_kx_keypair(ephPublic, ephSecret);
        out = ClientHelloPacket{};
        std::memcpy(out.publicKey, ephPublic, sizeof(ephPublic));
        begun = true;
        return true;
    }

    /// @brief 握手2の署名を、信じる公開鍵のどれかで確かめ、鍵を作る
    HelloResult FinishClient(const uint8_t* data, size_t size,
        const uint8_t(*trusted)[crypto_sign_PUBLICKEYBYTES], size_t trustedCount)
    {
        if (!begun || secure || size < sizeof(ServerHelloPacket)) return HelloResult::Malformed;
        ServerHelloPacket sh{};
        std::memcpy(&sh, data, sizeof(sh));
        if (sh.type != SecurePacketType::ServerHello) return HelloResult::Malformed;
        if (sh.version != PROTOCOL_VERSION) { Reset(); return HelloResult::BadVersion; }

        uint8_t msg[SIGNED_BYTES];
        SignedMessage(sh.version, ephPublic, sh.publicKey, msg);
        bool verified = false;
        for (size_t i = 0; i < trustedCount && !verified; ++i)
            verified = crypto_sign_verify_detached(sh.signature, msg, sizeof(msg), trusted[i]) == 0;
        if (!verified) { Reset(); return HelloResult::BadSignature; }

        // 相手の公開鍵が使えない値（小さい位数の点）なら、ここで断られる
        const bool ok = crypto_kx_client_session_keys(rxKey, txKey, ephPublic, ephSecret, sh.publicKey) == 0;
        sodium_memzero(ephSecret, sizeof(ephSecret));
        if (!ok) { Reset(); return HelloResult::Malformed; }
        secure = true;
        return HelloResult::Ok;
    }

    // ===== サーバー =====

    /// @brief 握手1を受けて使い捨ての鍵と行き帰りの鍵を作り、署名した握手2を作る
    HelloResult AcceptClient(const uint8_t* data, size_t size, const SignKeyPair& sign, ServerHelloPacket& out)
    {
        Reset();
        if (size < sizeof(ClientHelloPacket)) return HelloResult::Malformed;
        ClientHelloPacket ch{};
        std::memcpy(&ch, data, sizeof(ch));
        if (ch.type != SecurePacketType::ClientHello) return HelloResult::Malformed;
        if (ch.version != PROTOCOL_VERSION) return HelloResult::BadVersion;
        if (sodium_init() < 0) return HelloResult::Malformed;

        out = ServerHelloPacket{};
        uint8_t serverSecret[crypto_kx_SECRETKEYBYTES];
        crypto_kx_keypair(out.publicKey, serverSecret);
        const bool ok = crypto_kx_server_session_keys(rxKey, txKey, out.publicKey, serverSecret, ch.publicKey) == 0;
        sodium_memzero(serverSecret, sizeof(serverSecret));
        if (!ok) { Reset(); return HelloResult::Malformed; }

        uint8_t msg[SIGNED_BYTES];
        SignedMessage(out.version, ch.publicKey, out.publicKey, msg);
        crypto_sign_detached(out.signature, nullptr, msg, sizeof(msg), sign.secretKey);
        serverSide = true;
        secure = true;
        return HelloResult::Ok;
    }

    // ===== 引っ越し（N3） =====

    /// @brief 引っ越しの印の鍵（32B）を作る。行き用と帰り用の鍵から作るので、クライアントとサーバーで同じになる。
    ///        トークンからは作らない（申し出は新しい回線を通るが、鍵の材料が 256bit なので、印を持ち帰って総当たりされない）
    bool MigrateKey(uint8_t out[crypto_auth_KEYBYTES]) const
    {
        if (!secure) return false;
        // 向きをそろえる：クライアント → サーバーの鍵を先に、サーバー → クライアントの鍵を後に並べる
        uint8_t both[crypto_kx_SESSIONKEYBYTES * 2];
        std::memcpy(both, serverSide ? rxKey : txKey, crypto_kx_SESSIONKEYBYTES);
        std::memcpy(both + crypto_kx_SESSIONKEYBYTES, serverSide ? txKey : rxKey, crypto_kx_SESSIONKEYBYTES);
        // 用途の名前を入れて、暗号化の鍵とは別の鍵にする（BLAKE2b に2つの鍵を鍵として渡す）
        static const char label[] = "FAIRARENA-N3-migrate-v1";
        crypto_generichash(out, crypto_auth_KEYBYTES, (const uint8_t*)label, sizeof(label) - 1, both, sizeof(both));
        sodium_memzero(both, sizeof(both));
        return true;
    }

    // ===== 握手の後 =====

    /// @brief 包む。out には size + SEAL_OVERHEAD バイト書く。
    ///        reliable は ENet の信頼パケットで送るか（番号の数え方を分ける）
    bool Seal(const void* plain, size_t size, bool reliable, uint8_t* out)
    {
        if (!secure || size > SEAL_MAX_PLAIN) return false;
        uint64_t& next = reliable ? sendReliable : sendUnreliable;
        if (next >= COUNTER_LIMIT) return false;   // 番号を使い切った（実際には届かない数）
        const uint64_t counter = (reliable ? RELIABLE_BIT : 0) | next++;

        for (int i = 0; i < 8; ++i) out[i] = (uint8_t)(counter >> (8 * i));
        uint8_t nonce[crypto_aead_chacha20poly1305_ietf_NPUBBYTES];
        MakeNonce(counter, nonce);
        crypto_aead_chacha20poly1305_ietf_encrypt(out + 8, nullptr,
            (const uint8_t*)plain, size, nullptr, 0, nullptr, nonce, txKey);
        return true;
    }

    /// @brief ほどく。out には size - SEAL_OVERHEAD バイト書き、その大きさを outSize に返す
    OpenResult Open(const uint8_t* in, size_t size, uint8_t* out, size_t& outSize)
    {
        if (!secure || size < SEAL_OVERHEAD || size - SEAL_OVERHEAD > SEAL_MAX_PLAIN) return OpenResult::Malformed;
        uint64_t counter = 0;
        for (int i = 0; i < 8; ++i) counter |= (uint64_t)in[i] << (8 * i);

        // 番号だけで分かる送り直しは、ほどく前に捨てる
        const bool reliable = (counter & RELIABLE_BIT) != 0;
        const uint64_t n = counter & ~RELIABLE_BIT;
        if (reliable)
        {
            if (n < recvReliableNext) return OpenResult::Replay;
        }
        else if (haveUnreliable && n <= recvHighest)
        {
            const uint64_t back = recvHighest - n;
            if (back >= WINDOW) return OpenResult::TooOld;
            if (window.test((size_t)back)) return OpenResult::Replay;
        }

        uint8_t nonce[crypto_aead_chacha20poly1305_ietf_NPUBBYTES];
        MakeNonce(counter, nonce);
        unsigned long long plainLen = 0;
        if (crypto_aead_chacha20poly1305_ietf_decrypt(out, &plainLen, nullptr,
            in + 8, size - 8, nullptr, 0, nonce, rxKey) != 0)
            return OpenResult::BadTag;

        // 印が合ったので、受け取った印を付ける
        if (reliable) recvReliableNext = n + 1;
        else if (!haveUnreliable || n > recvHighest)
        {
            const uint64_t shift = haveUnreliable ? n - recvHighest : WINDOW;
            if (shift >= WINDOW) window.reset(); else window <<= (size_t)shift;
            window.set(0);
            recvHighest = n;
            haveUnreliable = true;
        }
        else window.set((size_t)(recvHighest - n));
        outSize = (size_t)plainLen;
        return OpenResult::Ok;
    }

private:
    static constexpr uint64_t RELIABLE_BIT = 1ull << 63;
    static constexpr uint64_t COUNTER_LIMIT = RELIABLE_BIT - 1;
    static constexpr size_t   WINDOW = 256;   ///< 送り直しを断る窓（netcode.io が勧める大きさ）
    /// @brief 署名する文字列：用途と方式の名前 16B ＋ 版 2B ＋ クライアントとサーバーの使い捨ての公開鍵
    static constexpr size_t SIGNED_BYTES = 16 + 2 + crypto_kx_PUBLICKEYBYTES * 2;

    static void SignedMessage(uint16_t version, const uint8_t* clientKey, const uint8_t* serverKey, uint8_t* out)
    {
        static const char label[16] = { 'F','A','I','R','A','R','E','N','A','-','S','-','v','1','\0','\0' };
        std::memcpy(out, label, 16);
        out[16] = (uint8_t)(version & 0xFF);
        out[17] = (uint8_t)(version >> 8);
        std::memcpy(out + 18, clientKey, crypto_kx_PUBLICKEYBYTES);
        std::memcpy(out + 18 + crypto_kx_PUBLICKEYBYTES, serverKey, crypto_kx_PUBLICKEYBYTES);
    }

    static void MakeNonce(uint64_t counter, uint8_t* nonce)
    {
        std::memset(nonce, 0, 4);
        for (int i = 0; i < 8; ++i) nonce[4 + i] = (uint8_t)(counter >> (8 * i));
    }

    static_assert(crypto_kx_SESSIONKEYBYTES * 2 <= crypto_generichash_KEYBYTES_MAX, "引っ越しの鍵の材料は BLAKE2b の鍵に入る大きさ");

    bool    secure = false;
    bool    begun = false;            ///< クライアント：握手1を作った
    bool    serverSide = false;       ///< サーバー側の握手で鍵を作った（引っ越しの鍵で、行きと帰りの鍵の並びをそろえる）
    uint8_t ephPublic[crypto_kx_PUBLICKEYBYTES] = {};
    uint8_t ephSecret[crypto_kx_SECRETKEYBYTES] = {};   ///< クライアントの使い捨ての秘密の鍵。握手が済んだら消す
    uint8_t rxKey[crypto_kx_SESSIONKEYBYTES] = {};      ///< 受け取る向きの鍵
    uint8_t txKey[crypto_kx_SESSIONKEYBYTES] = {};      ///< 送る向きの鍵
    uint64_t sendReliable = 0;        ///< 次に使う番号（信頼パケット）
    uint64_t sendUnreliable = 0;      ///< 次に使う番号（信頼しないパケット）
    uint64_t recvReliableNext = 0;    ///< 次に受け取ってよい信頼パケットの番号の下限
    uint64_t recvHighest = 0;         ///< 受け取った信頼しないパケットの一番大きい番号
    bool     haveUnreliable = false;  ///< 信頼しないパケットを1つでも受け取ったか
    std::bitset<WINDOW> window;       ///< ビット i が recvHighest - i を受け取った印
};