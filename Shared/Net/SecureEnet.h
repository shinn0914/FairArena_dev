#pragma once
#include <enet/enet.h>
#include "Net/SecureChannel.h"

/**
 * @file SecureEnet.h
 * @brief SecureChannel を ENet の送受信につなぐ（S）。
 *        握手の後は、どの向きもこの2つだけを通す。暗号化せずに送るのは、握手と、
 *        握手の前に版違いを断るパケット（古いクライアント向け）だけ。
 */

 /// @brief 包んで送る。握手が済んでいなければ送らずに false
inline bool SecureSend(ENetPeer* peer, SecureChannel& channel, const void* data, size_t size, uint32_t flags)
{
    if (!peer || size > SEAL_MAX_PLAIN) return false;
    ENetPacket* packet = enet_packet_create(nullptr, size + SEAL_OVERHEAD, flags);
    if (!packet) return false;
    if (!channel.Seal(data, size, (flags & ENET_PACKET_FLAG_RELIABLE) != 0, packet->data))
    {
        enet_packet_destroy(packet);
        return false;
    }
    if (enet_peer_send(peer, 0, packet) != 0)
    {
        enet_packet_destroy(packet);
        return false;
    }
    return true;
}

/// @brief 暗号化せずに送る（握手と、握手の前に版違いを断るときだけ）
inline void SendPlain(ENetPeer* peer, const void* data, size_t size)
{
    enet_peer_send(peer, 0, enet_packet_create(data, size, ENET_PACKET_FLAG_RELIABLE));
}

/// @brief 届いたパケットをその場でほどく。Ok なら packet の中身と長さが元のパケットになる
inline SecureChannel::OpenResult SecureOpen(SecureChannel& channel, ENetPacket* packet)
{
    uint8_t plain[SEAL_MAX_PLAIN];
    size_t plainSize = 0;
    const SecureChannel::OpenResult r = channel.Open(packet->data, packet->dataLength, plain, plainSize);
    if (r != SecureChannel::OpenResult::Ok) return r;
    std::memcpy(packet->data, plain, plainSize);
    packet->dataLength = plainSize;
    return r;
}

/// @brief ほどけずに捨てたパケットの数（サーバーが1秒ごとにまとめてログに出す）
struct SecureDropStats
{
    uint32_t malformed = 0, badTag = 0, replay = 0, tooOld = 0;

    void Count(SecureChannel::OpenResult r)
    {
        switch (r)
        {
        case SecureChannel::OpenResult::Malformed: ++malformed; break;
        case SecureChannel::OpenResult::BadTag:    ++badTag; break;
        case SecureChannel::OpenResult::Replay:    ++replay; break;
        case SecureChannel::OpenResult::TooOld:    ++tooOld; break;
        default: break;
        }
    }
    bool Any() const { return malformed + badTag + replay + tooOld > 0; }
};

/// @brief つなぐ先が 127.x.x.x か（開発用の鍵を信じてよいか）。ENetAddress::host は通信の並び
inline bool IsLoopbackHost(enet_uint32 host)
{
    return ((const uint8_t*)&host)[0] == 127;
}
