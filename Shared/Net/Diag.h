#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

/**
 * @file Diag.h
 * @brief 接続診断（N1）の問い合わせと返事、観測した外向きの住所から言えること。
 *        問い合わせは ENet の外の UDP で、ロビー（7778）とゲームサーバー（7800〜7803）に送る。
 *        サーバーは ENet が読む前に見分けて答える（Net/DiagEnet.h）。通信の版には関わらない。
 *        返事には、サーバーから見えた送り元の住所を入れる（STUN と同じ考え方で、ゲームの口が外からどう見えるか）。
 *        返事は問い合わせと同じ大きさにする（送り元を偽った問い合わせで、大きな返事を他人へ送らせないため）。
 */

static constexpr uint16_t DIAG_VERSION = 1;

/// @brief 答えたサーバーの種類
enum class DiagService : uint8_t
{
    Lobby = 1,
    Game = 2,
};

#pragma pack(push, 1)
/// @brief 問い合わせ（クライアント → ロビー・ゲームサーバー）
struct DiagProbePacket
{
    char     magic[4] = { 'F', 'A', 'D', 'Q' };
    uint16_t version = DIAG_VERSION;
    uint16_t reserved = 0;
    uint32_t nonce = 0;        ///< 返事と組み合わせる番号（クライアントが決める）
    uint8_t  padding[8] = {};  ///< 返事に住所を入れる分だけ、問い合わせを大きく作る
};

/// @brief 返事（ロビー・ゲームサーバー → クライアント）
struct DiagReplyPacket
{
    char        magic[4] = { 'F', 'A', 'D', 'R' };
    uint16_t    version = DIAG_VERSION;
    DiagService service = DiagService::Lobby;
    uint8_t     reserved = 0;
    uint32_t    nonce = 0;            ///< 問い合わせの番号をそのまま返す
    uint32_t    observedHost = 0;     ///< 見えた送り元の IP（ENetAddress::host と同じ、通信の並び）
    uint16_t    observedPort = 0;     ///< 見えた送り元のポート
    uint16_t    protocolVersion = 0;  ///< サーバーの通信の版（PROTOCOL_VERSION）
};
#pragma pack(pop)

static_assert(sizeof(DiagProbePacket) == 20, "DiagProbePacket は 20B");
static_assert(sizeof(DiagReplyPacket) <= sizeof(DiagProbePacket), "返事は問い合わせより大きくしない");

/// @brief 届いた UDP が診断の問い合わせか（大きさと印がちょうど合うものだけ。ほかは ENet に渡す）
inline bool IsDiagProbe(const void* data, size_t size)
{
    if (size != sizeof(DiagProbePacket)) return false;
    DiagProbePacket p;
    std::memcpy(&p, data, sizeof(p));
    return std::memcmp(p.magic, DiagProbePacket{}.magic, 4) == 0 && p.version == DIAG_VERSION;
}

/// @brief 問い合わせへの返事を作る
inline DiagReplyPacket MakeDiagReply(const void* probe, DiagService service,
    uint32_t observedHost, uint16_t observedPort, uint16_t protocolVersion)
{
    DiagProbePacket p;
    std::memcpy(&p, probe, sizeof(p));
    DiagReplyPacket r;
    r.service = service;
    r.nonce = p.nonce;
    r.observedHost = observedHost;
    r.observedPort = observedPort;
    r.protocolVersion = protocolVersion;
    return r;
}

/// @brief 届いた UDP が、nonce の問い合わせへの返事か
inline bool ReadDiagReply(const void* data, size_t size, uint32_t nonce, DiagReplyPacket& out)
{
    if (size != sizeof(DiagReplyPacket)) return false;
    std::memcpy(&out, data, sizeof(out));
    return std::memcmp(out.magic, DiagReplyPacket{}.magic, 4) == 0
        && out.version == DIAG_VERSION && out.nonce == nonce;
}

/// @brief 外向きの住所（IP は通信の並び、ポートはふつうの数）
struct DiagEndpoint
{
    bool     valid = false;
    uint32_t host = 0;
    uint16_t port = 0;

    bool SameAs(const DiagEndpoint& o) const { return host == o.host && port == o.port; }
};

/// @brief 同じ手元のポートから調べた、外向きの住所の一覧
struct DiagNatInput
{
    DiagEndpoint local;      ///< 手元の住所
    DiagEndpoint stunA;      ///< STUN 3478 で見えた住所
    DiagEndpoint stunB;      ///< STUN 3479 で見えた住所
    DiagEndpoint stunLater;  ///< 数秒あけて、もう一度 3478 で見えた住所
    DiagEndpoint lobby;      ///< ロビーの返事に入っていた住所
    DiagEndpoint game;       ///< ゲームサーバーの返事に入っていた住所
};

/// @brief 観測から言えること。NAT の種類は断定しない（RFC 5389 が古い種類分けを捨てた。設計書 6節）
struct DiagNatFindings
{
    bool known = false;             ///< 外向きの住所が1つでも分かった
    bool behindNat = false;         ///< 外向きの住所が手元と違う（NAT の内側）
    bool portPreserved = false;     ///< NAT の内側でも、手元のポートがそのまま外でも使われた
    bool portByDestination = false; ///< 宛先によって外向きの住所が変わった
    bool comparedDestinations = false; ///< 宛先の違う住所を2つ以上比べられた
    bool changedOverTime = false;   ///< 数秒あけたら外向きの住所が変わった
};

/// @brief 観測した住所を比べる
inline DiagNatFindings ClassifyNat(const DiagNatInput& in)
{
    DiagNatFindings f;
    const DiagEndpoint* seen[] = { &in.stunA, &in.stunB, &in.lobby, &in.game };
    const DiagEndpoint* first = nullptr;
    int count = 0;
    for (const DiagEndpoint* e : seen)
    {
        if (!e->valid) continue;
        ++count;
        if (!first) { first = e; continue; }
        if (!e->SameAs(*first)) f.portByDestination = true;
    }
    if (!first) return f;
    f.known = true;
    f.comparedDestinations = (count >= 2);
    f.behindNat = !(in.local.valid && first->SameAs(in.local));
    f.portPreserved = f.behindNat && in.local.valid && first->port == in.local.port && !f.portByDestination;
    f.changedOverTime = in.stunA.valid && in.stunLater.valid && !in.stunLater.SameAs(in.stunA);
    return f;
}