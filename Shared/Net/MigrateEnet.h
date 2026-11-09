#pragma once
#include <enet/enet.h>
#include "Net/Migrate.h"

/**
 * @file MigrateEnet.h
 * @brief 引っ越し（N3）を ENet につなぐ部分。ENet のソースは変えず、enet.h に出ている値だけを使う。
 */

/// @brief 引っ越しのパケットを、ENet のホストと同じ口から送る（ENet の外の UDP）
template <class P> inline void SendMigrate(ENetHost* host, const ENetAddress& to, const P& p)
{
    ENetBuffer buf;
    buf.data = (void*)&p;
    buf.dataLength = sizeof(p);
    enet_socket_send(host->socket, &to, &buf, 1);
}

/**
 * @brief 返事の無い信頼パケットを、次の enet_host_service ですぐ送り直させる。
 *        ENet は届かないたびに送り直しの待ちを倍にする（protocol.c の enet_protocol_check_timeouts）。
 *        RTT 25ms なら 45→90→180→…→1440ms と伸び、数秒の途切れの後は、通信が戻っても次の送り直しまで秒単位で待つ。
 *        その間は、後ろの試合の状態（信頼しないパケット）も、前の信頼パケットを待って ENet が渡さない。
 *        待ちを 0 にすると次の enet_host_service で送り直し、そのとき今の RTT から待ちを測り直す
 *        （enet_protocol_check_outgoing_commands が、0 なら入れ直す）。
 */
inline void KickReliableResends(ENetHost* host, ENetPeer* peer)
{
    for (ENetListIterator it = enet_list_begin(&peer->sentReliableCommands);
        it != enet_list_end(&peer->sentReliableCommands); it = enet_list_next(it))
        ((ENetOutgoingCommand*)it)->roundTripTimeout = 0;
    peer->nextTimeout = host->serviceTime;
}
