#pragma once
#include <enet/enet.h>
#include "Net/Diag.h"
#include "Net/Packets.h"   // PROTOCOL_VERSION

/**
 * @file DiagEnet.h
 * @brief 接続診断の問い合わせに、ENet が読む前に答える（N1）。ロビーとゲームサーバーで使う。
 *        ENet の host->intercept（届いた生の UDP を ENet より先に見られるフック）に付ける。ENet のソースは変えない。
 *        問い合わせでないもの（ENet のパケット）は、そのまま ENet に渡す。
 */
namespace DiagEnet
{
    /// @brief 1秒に返す返事の上限。送り元を偽った問い合わせがたくさん来ても、ここまでしか返さない
    static constexpr uint32_t MAX_REPLIES_PER_SEC = 200;

    /// @return 問い合わせなら 1（答えた。ENet には渡さない）、ほかは 0
    inline int Answer(ENetHost* host, DiagService service)
    {
        if (!IsDiagProbe(host->receivedData, host->receivedDataLength)) return 0;
        static enet_uint32 windowStart = 0;
        static uint32_t sent = 0;
        const enet_uint32 now = enet_time_get();
        if (now - windowStart >= 1000) { windowStart = now; sent = 0; }
        if (sent >= MAX_REPLIES_PER_SEC) return 1;   // 上限を超えた分は答えずに捨てる
        ++sent;

        const DiagReplyPacket reply = MakeDiagReply(host->receivedData, service,
            host->receivedAddress.host, host->receivedAddress.port, PROTOCOL_VERSION);
        ENetBuffer buf;
        buf.data = (void*)&reply;
        buf.dataLength = sizeof(reply);
        enet_socket_send(host->socket, &host->receivedAddress, &buf, 1);
        return 1;
    }

    inline int ENET_CALLBACK LobbyIntercept(ENetHost* host, ENetEvent*) { return Answer(host, DiagService::Lobby); }
    inline int ENET_CALLBACK GameIntercept(ENetHost* host, ENetEvent*) { return Answer(host, DiagService::Game); }
}