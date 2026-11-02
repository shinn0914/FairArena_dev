#include "Net/Diag.h"
#include "Net/Stun.h"
#include "TestCheck.h"
#include <cstring>

/**
 * @file DiagTests.cpp
 * @brief 接続診断（N1）の自己試験。診断の問い合わせと返事、外向きの住所の比べ方、STUN の読み書きを確かめる。
 */
namespace DiagTest
{
    using Test::Result;
    using Test::Check;

    /// @brief a.b.c.d:port の住所（IP は通信の並び）
    DiagEndpoint Ep(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port)
    {
        DiagEndpoint e;
        const uint8_t bytes[4] = { a, b, c, d };
        std::memcpy(&e.host, bytes, 4);
        e.port = port;
        e.valid = true;
        return e;
    }

    /// @brief RFC 5769 の 2.2 の例（IPv4 の Binding の成功の返事。見えた住所は 192.0.2.1:32853）
    const uint8_t RFC5769_RESPONSE[80] =
    {
        0x01, 0x01, 0x00, 0x3c, 0x21, 0x12, 0xa4, 0x42, 0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34, 0xd6, 0x86,
        0xfa, 0x87, 0xdf, 0xae, 0x80, 0x22, 0x00, 0x0b, 0x74, 0x65, 0x73, 0x74, 0x20, 0x76, 0x65, 0x63,
        0x74, 0x6f, 0x72, 0x20, 0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0xa1, 0x47, 0xe1, 0x12, 0xa6, 0x43,
        0x00, 0x08, 0x00, 0x14, 0x2b, 0x91, 0xf5, 0x99, 0xfd, 0x9e, 0x90, 0xc3, 0x8c, 0x74, 0x89, 0xf9,
        0x2a, 0xf9, 0xba, 0x53, 0xf0, 0x6b, 0xe7, 0xd7, 0x80, 0x28, 0x00, 0x04, 0xc0, 0x7d, 0x4c, 0x96,
    };
    const uint8_t RFC5769_TXID[Stun::TXID_SIZE] =
    {
        0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34, 0xd6, 0x86, 0xfa, 0x87, 0xdf, 0xae,
    };

    void RunPackets(Result& r)
    {
        Check(r, sizeof(DiagProbePacket) == 20 && sizeof(DiagReplyPacket) == 20, "N1: 診断の問い合わせと返事は 20B（返事は大きくしない）");

        DiagProbePacket probe;
        probe.nonce = 0x12345678;
        Check(r, IsDiagProbe(&probe, sizeof(probe)), "N1: 問い合わせを見分けられる");
        Check(r, !IsDiagProbe(&probe, sizeof(probe) - 1), "N1: 大きさの違うものは問い合わせではない（ENet に渡す）");
        DiagProbePacket bad = probe;
        bad.magic[3] = 'X';
        Check(r, !IsDiagProbe(&bad, sizeof(bad)), "N1: 印の違うものは問い合わせではない");
        bad = probe;
        bad.version = DIAG_VERSION + 1;
        Check(r, !IsDiagProbe(&bad, sizeof(bad)), "N1: 版の違う問い合わせには答えない");
        uint8_t enetLike[20] = { 0x0f, 0xff, 0x12, 0x34, 0x82, 0xff };   // ENet の接続の始まりに似たもの
        Check(r, !IsDiagProbe(enetLike, sizeof(enetLike)), "N1: ENet のパケットは問い合わせと見なさない");

        const uint8_t seen[4] = { 203, 0, 113, 4 };
        uint32_t seenHost = 0;
        std::memcpy(&seenHost, seen, 4);
        const DiagReplyPacket reply = MakeDiagReply(&probe, DiagService::Game, seenHost, 50123, 5);
        DiagReplyPacket got;
        Check(r, ReadDiagReply(&reply, sizeof(reply), 0x12345678, got)
            && got.service == DiagService::Game && got.observedHost == seenHost && got.observedPort == 50123
            && got.protocolVersion == 5, "N1: 返事に見えた住所と版が入り、番号で組み合わせられる");
        Check(r, !ReadDiagReply(&reply, sizeof(reply), 0x12345679, got), "N1: 番号の違う返事は受けない");
        Check(r, !ReadDiagReply(&probe, sizeof(probe), 0x12345678, got), "N1: 問い合わせを返事と取り違えない");
    }

    void RunNat(Result& r)
    {
        DiagNatInput none;
        Check(r, !ClassifyNat(none).known, "N1: 何も分からなければ、何も言わない");

        // NAT なし：外から見た住所が手元と同じ
        DiagNatInput open;
        open.local = Ep(198, 51, 100, 7, 50000);
        open.stunA = open.stunB = open.lobby = Ep(198, 51, 100, 7, 50000);
        DiagNatFindings f = ClassifyNat(open);
        Check(r, f.known && !f.behindNat && !f.portByDestination && f.comparedDestinations, "N1: 外と手元が同じなら NAT なし");

        // NAT の内側で、ポートはそのまま・宛先によらず同じ
        DiagNatInput kept;
        kept.local = Ep(192, 168, 1, 5, 50000);
        kept.stunA = kept.stunB = kept.game = Ep(203, 0, 113, 4, 50000);
        f = ClassifyNat(kept);
        Check(r, f.behindNat && f.portPreserved && !f.portByDestination, "N1: NAT の内側でポートがそのままなら、そう言える");

        // 宛先によって外向きのポートが変わる
        DiagNatInput byDest = kept;
        byDest.stunB = Ep(203, 0, 113, 4, 61000);
        f = ClassifyNat(byDest);
        Check(r, f.behindNat && f.portByDestination && !f.portPreserved, "N1: 宛先でポートが変わったら、そう言える");
        DiagNatInput gameDiffers = kept;
        gameDiffers.game = Ep(203, 0, 113, 4, 61001);
        Check(r, ClassifyNat(gameDiffers).portByDestination, "N1: ゲームの口だけ違っても、宛先で変わったと言える");

        // 時間で変わる
        DiagNatInput later = kept;
        later.stunLater = Ep(203, 0, 113, 4, 50001);
        Check(r, ClassifyNat(later).changedOverTime, "N1: 数秒あけて変わったら、そう言える");
        later.stunLater = kept.stunA;
        Check(r, !ClassifyNat(later).changedOverTime, "N1: 数秒あけても同じなら、変わったと言わない");

        // 宛先が1つだけなら比べられない
        DiagNatInput single;
        single.local = Ep(192, 168, 1, 5, 50000);
        single.stunA = Ep(203, 0, 113, 4, 40000);
        f = ClassifyNat(single);
        Check(r, f.behindNat && !f.comparedDestinations && !f.portByDestination, "N1: 宛先が1つだけなら、宛先による違いは言わない");
    }

    void RunStun(Result& r)
    {
        uint8_t txid[Stun::TXID_SIZE];
        for (size_t i = 0; i < sizeof(txid); ++i) txid[i] = (uint8_t)(0xA0 + i);
        uint8_t req[Stun::HEADER_SIZE];
        Stun::WriteBindingRequest(req, txid);
        Check(r, req[0] == 0x00 && req[1] == 0x01 && req[4] == 0x21 && req[5] == 0x12 && req[6] == 0xa4 && req[7] == 0x42
            && std::memcmp(req + 8, txid, sizeof(txid)) == 0, "N1: 問い合わせの頭（Binding・magic cookie・番号）が RFC 5389 のとおり");

        uint32_t host = 0;
        uint16_t port = 0;
        const DiagEndpoint expect = Ep(192, 0, 2, 1, 32853);
        Check(r, Stun::ReadBindingResponse(RFC5769_RESPONSE, sizeof(RFC5769_RESPONSE), RFC5769_TXID, host, port)
            && host == expect.host && port == 32853, "N1: RFC 5769 の例の返事から、見えた住所 192.0.2.1:32853 を読める");

        uint8_t otherTxid[Stun::TXID_SIZE];
        std::memcpy(otherTxid, RFC5769_TXID, sizeof(otherTxid));
        otherTxid[0] ^= 1;
        Check(r, !Stun::ReadBindingResponse(RFC5769_RESPONSE, sizeof(RFC5769_RESPONSE), otherTxid, host, port),
            "N1: 番号の違う返事は受けない");
        Check(r, !Stun::ReadBindingResponse(RFC5769_RESPONSE, 40, RFC5769_TXID, host, port), "N1: 途中で切れた返事は受けない");
        uint8_t changed[sizeof(RFC5769_RESPONSE)];
        std::memcpy(changed, RFC5769_RESPONSE, sizeof(changed));
        changed[47] ^= 1;   // 見えた住所の最後の1バイト
        Check(r, !Stun::ReadBindingResponse(changed, sizeof(changed), RFC5769_TXID, host, port),
            "N1: 1バイト書き換えた返事は受けない（FINGERPRINT が合わない）");
        Check(r, !Stun::ReadBindingResponse(req, sizeof(req), txid, host, port), "N1: 問い合わせを返事と取り違えない");
    }

    void Run(Result& r)
    {
        RunPackets(r);
        RunNat(r);
        RunStun(r);
    }
}

void RunDiagTests(Test::Result& r)
{
    DiagTest::Run(r);
}