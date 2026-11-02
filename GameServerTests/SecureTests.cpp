#include "Net/SecureChannel.h"
#include "Net/SignKeys.h"
#include "TestCheck.h"
#include <cstring>
#include <vector>

/**
 * @file SecureTests.cpp
 * @brief 試合の通信の暗号化（S）の自己試験。握手・包む・ほどく・書き換え・送り直し・窓・鍵のファイルを確かめる。
 */
namespace SecureTest
{
    using Test::Result;
    using Test::Check;
    using Hello = SecureChannel::HelloResult;
    using Opened = SecureChannel::OpenResult;

    /// @brief openssl genpkey -algorithm ed25519 -outform DER で作った試験用の鍵と、openssl が出した公開鍵
    const uint8_t TEST_DER[48] =
    {
        0x30, 0x2e, 0x02, 0x01, 0x00, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20,
        0x51, 0x7d, 0x57, 0xfb, 0xc4, 0xb7, 0xa0, 0x3c, 0x1a, 0xee, 0x89, 0x60, 0x88, 0xce, 0x6a, 0xf3,
        0xc8, 0xe3, 0x13, 0x0a, 0x8b, 0x24, 0x36, 0xcc, 0x65, 0x6f, 0x54, 0x38, 0x01, 0x78, 0xac, 0x7f,
    };
    const uint8_t TEST_PUBLIC[32] =
    {
        0x38, 0xc8, 0x7b, 0x45, 0xd5, 0xa2, 0x1b, 0xc4, 0x70, 0x51, 0xd5, 0x7e, 0xf1, 0xf8, 0x9f, 0x55,
        0xeb, 0xe9, 0x1d, 0xf5, 0xc0, 0xfc, 0x1d, 0x58, 0xbf, 0x3b, 0x7a, 0xc6, 0xd2, 0xc8, 0xfa, 0x5a,
    };

    /// @brief 開発用の鍵のサーバーと、それを信じるクライアントで握手する
    bool Handshake(SecureChannel& client, SecureChannel& server, const SignKeyPair& serverKey,
        const uint8_t(*trusted)[32], size_t trustedCount, Hello* clientResult = nullptr)
    {
        ClientHelloPacket ch{};
        if (!client.BeginClient(ch)) return false;
        ServerHelloPacket sh{};
        if (server.AcceptClient((const uint8_t*)&ch, sizeof(ch), serverKey, sh) != Hello::Ok) return false;
        const Hello r = client.FinishClient((const uint8_t*)&sh, sizeof(sh), trusted, trustedCount);
        if (clientResult) *clientResult = r;
        return r == Hello::Ok;
    }

    std::vector<uint8_t> SealOf(SecureChannel& ch, const char* text, bool reliable)
    {
        std::vector<uint8_t> out(std::strlen(text) + SEAL_OVERHEAD);
        if (!ch.Seal(text, std::strlen(text), reliable, out.data())) out.clear();
        return out;
    }

    Opened OpenOf(SecureChannel& ch, const std::vector<uint8_t> & sealed, std::string* text = nullptr)
    {
        uint8_t plain[SEAL_MAX_PLAIN];
        size_t n = 0;
        const Opened r = ch.Open(sealed.data(), sealed.size(), plain, n);
        if (r == Opened::Ok && text) text->assign((const char*)plain, n);
        return r;
    }

    void Run(Result& r)
    {
        Check(r, SEAL_OVERHEAD == 24, "S: 包むと24バイト増える（番号 8B ＋ 印 16B）");
        Check(r, sizeof(ClientHelloPacket) == 35 && sizeof(ServerHelloPacket) == 99, "S: 握手のパケットの大きさ（35B・99B）");

        // 鍵のファイル：openssl の形から、openssl と同じ公開鍵ができる
        SignKeyPair fileKey{};
        Check(r, SignKeyFromPkcs8(TEST_DER, sizeof(TEST_DER), fileKey), "S: openssl の ed25519 の DER を読める");
        Check(r, std::memcmp(fileKey.publicKey, TEST_PUBLIC, 32) == 0, "S: 鍵のファイルから openssl と同じ公開鍵ができる");
        uint8_t shortDer[48];
        std::memcpy(shortDer, TEST_DER, sizeof(shortDer));
        Check(r, !SignKeyFromPkcs8(shortDer, 47, fileKey), "S: 長さの違う鍵のファイルは断る");
        shortDer[11] ^= 1;   // ed25519 でない形
        Check(r, !SignKeyFromPkcs8(shortDer, 48, fileKey), "S: 形の違う鍵のファイルは断る");
        SignKeyFromPkcs8(TEST_DER, sizeof(TEST_DER), fileKey);

        SignKeyPair devKey{};
        Check(r, SignKeyFromSeed(DEV_SIGN_SEED, devKey), "S: 開発用の鍵を種から作れる");
        Check(r, std::memcmp(devKey.publicKey, DEV_SIGN_PUBLIC_KEY, 32) == 0, "S: 開発用の鍵の公開の半分が埋め込んだものと同じ");

        uint8_t trusted[MAX_TRUSTED_SIGN_KEYS][32];
        const size_t remoteCount = CollectTrustedSignKeys(false, trusted, MAX_TRUSTED_SIGN_KEYS);
        Check(r, remoteCount == PRODUCTION_SIGN_KEY_COUNT, "S: 127.0.0.1 以外では開発用の鍵を信じない");
        const size_t localCount = CollectTrustedSignKeys(true, trusted, MAX_TRUSTED_SIGN_KEYS);
        Check(r, localCount == PRODUCTION_SIGN_KEY_COUNT + 1, "S: 127.0.0.1 では開発用の鍵も信じる");

        // 握手
        SecureChannel client, server;
        Check(r, !client.IsSecure() && !server.IsSecure(), "S: 握手の前は包めない状態");
        Check(r, Handshake(client, server, devKey, trusted, localCount), "S: 開発用の鍵で握手が済む");
        Check(r, client.IsSecure() && server.IsSecure(), "S: 握手の後は両方とも包める状態");

        // 本番の鍵だけを信じるクライアントは、開発用の鍵のサーバーを断る
        {
            SecureChannel c, s;
            Hello result = Hello::Ok;
            Check(r, !Handshake(c, s, devKey, trusted, remoteCount, &result) && result == Hello::BadSignature,
                "S: 信じていない鍵のサーバーは断る（127.0.0.1 以外の開発用の鍵）");
            Check(r, !c.IsSecure(), "S: 断ったら包めない状態のまま");
        }
        // 別の鍵（試験用の鍵）で署名したサーバーも断る
        {
            SecureChannel c, s;
            Hello result = Hello::Ok;
            Check(r, !Handshake(c, s, fileKey, trusted, localCount, &result) && result == Hello::BadSignature,
                "S: 違う鍵で署名したサーバーは断る");
        }
        // 握手2を書き換える（通り道で使い捨ての鍵を差し替える）と、署名が合わない
        {
            SecureChannel c, s;
            ClientHelloPacket ch{};
            c.BeginClient(ch);
            ServerHelloPacket sh{};
            s.AcceptClient((const uint8_t*)&ch, sizeof(ch), devKey, sh);
            sh.publicKey[0] ^= 1;
            Check(r, c.FinishClient((const uint8_t*)&sh, sizeof(sh), trusted, localCount) == Hello::BadSignature,
                "S: 握手2の使い捨ての鍵を差し替えると断る");
        }
        // 版の違う握手1
        {
            SecureChannel c, s;
            ClientHelloPacket ch{};
            c.BeginClient(ch);
            ch.version = PROTOCOL_VERSION - 1;
            ServerHelloPacket sh{};
            Check(r, s.AcceptClient((const uint8_t*)&ch, sizeof(ch), devKey, sh) == Hello::BadVersion && !s.IsSecure(),
                "S: 版の違う握手1は断る");
            Check(r, s.AcceptClient((const uint8_t*)&ch, sizeof(ch) - 1, devKey, sh) == Hello::Malformed,
                "S: 短い握手1は断る");
        }

        // 包んでほどく（両方の向き、信頼する・しない）
        std::string text;
        auto a = SealOf(client, "join", true);
        Check(r, a.size() == 4 + SEAL_OVERHEAD, "S: 包んだ大きさ");
        Check(r, OpenOf(server, a, &text) == Opened::Ok && text == "join", "S: クライアント → サーバーで元に戻る（信頼）");
        auto b = SealOf(server, "state", false);
        Check(r, OpenOf(client, b, &text) == Opened::Ok && text == "state", "S: サーバー → クライアントで元に戻る（信頼しない）");
        Check(r, std::memcmp(b.data() + 8, "state", 5) != 0, "S: 中身はそのままの形で流れない");
        Check(r, OpenOf(client, a) == Opened::BadTag, "S: 自分が送った向きのパケットはほどけない");

        // 書き換え・送り直し
        auto c1 = SealOf(client, "input-1", false);
        auto tampered = c1;
        tampered[10] ^= 0x01;
        Check(r, OpenOf(server, tampered) == Opened::BadTag, "S: 中身を1ビット書き換えたら捨てる");
        auto badCounter = c1;
        badCounter[0] ^= 0x01;
        Check(r, OpenOf(server, badCounter) == Opened::BadTag, "S: 番号を書き換えたら捨てる");
        Check(r, OpenOf(server, c1) == Opened::Ok, "S: 書き換えの後でも本物は受ける");
        Check(r, OpenOf(server, c1) == Opened::Replay, "S: 同じパケットの送り直しは捨てる（信頼しない）");
        Check(r, OpenOf(server, a) == Opened::Replay, "S: 同じパケットの送り直しは捨てる（信頼）");

        // 窓：順番違いは受け、窓より古いものは捨てる
        std::vector<std::vector<uint8_t>> inputs;
        for (int i = 0; i < 300; ++i) inputs.push_back(SealOf(client, "x", false));
        Check(r, OpenOf(server, inputs[299]) == Opened::Ok, "S: 先の番号が先に届いても受ける");
        Check(r, OpenOf(server, inputs[200]) == Opened::Ok, "S: 窓の中の後から届いた番号は受ける");
        Check(r, OpenOf(server, inputs[200]) == Opened::Replay, "S: 窓の中の送り直しは捨てる");
        Check(r, OpenOf(server, inputs[10]) == Opened::TooOld, "S: 窓より古い番号は捨てる");

        // 偽のパケットで窓を進めさせない
        {
            auto real = SealOf(client, "y", false);
            auto forged = SealOf(client, "z", false);
            for (int i = 0; i < 8; ++i) forged[i] = 0xFF;   // とても大きい番号（最上位ビットは信頼しないパケットの側に戻す）
            forged[7] = 0x7F;
            forged[12] ^= 1;
            Check(r, OpenOf(server, forged) == Opened::BadTag, "S: 印の合わない大きい番号は捨てる");
            Check(r, OpenOf(server, real) == Opened::Ok, "S: 偽のパケットの後でも窓は動いていない");
        }

        // 信頼パケットは前より大きい番号だけ
        {
            auto r1 = SealOf(server, "r1", true);
            auto r2 = SealOf(server, "r2", true);
            Check(r, OpenOf(client, r2) == Opened::Ok, "S: 信頼パケットを受ける");
            Check(r, OpenOf(client, r1) == Opened::Replay, "S: 信頼パケットの前の番号は捨てる");
        }

        // 握手の前・壊れたパケット
        {
            SecureChannel fresh;
            uint8_t out[64];
            Check(r, !fresh.Seal("a", 1, true, out), "S: 握手の前は包めない");
            Check(r, OpenOf(fresh, a) == Opened::Malformed, "S: 握手の前はほどけない");
            std::vector<uint8_t> tiny(SEAL_OVERHEAD - 1, 0);
            Check(r, OpenOf(server, tiny) == Opened::Malformed, "S: 短すぎるパケットは捨てる");
            std::vector<uint8_t> big(SEAL_MAX_PLAIN + 1);
            Check(r, !client.Seal(big.data(), big.size(), false, out), "S: 上限より大きい中身は包まない");
        }

        // 接続し直したら（Reset）前の鍵は使えない
        {
            auto old = SealOf(client, "old", false);
            server.Reset();
            Check(r, !server.IsSecure() && OpenOf(server, old) == Opened::Malformed, "S: 鍵を消したらほどけない");
            for (size_t i = 0; i < PRODUCTION_SIGN_KEY_COUNT; ++i)
                Check(r, crypto_core_ed25519_is_valid_point(PRODUCTION_SIGN_KEYS[i]) == 1, "S: 本番の公開鍵が ed25519 の鍵として正しい（写し間違いがない）");
        }
    }
}

void RunSecureTests(Test::Result& r)
{
    SecureTest::Run(r);
}