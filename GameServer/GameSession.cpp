#include "GameSession.h"
#include "Packets.h"
#include <enet/enet.h>
#include<cstring>
#include <iostream>

GameSession::GameSession(ENetPeer* p0, ENetPeer* p1)
{
    peers[0] = p0;
    peers[1] = p1;
}

void GameSession::Start()
{
    for (uint8_t i = 0; i < 2; i++)
    {
        GameStartPacket pkt{};
        pkt.playerID = i;

        ENetPacket* ep = enet_packet_create(&pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);
        enet_peer_send(peers[i], 0, ep);
        std::cout << "[GameSession] GameStart 送信 playerID=" << (int)i << "\n";
    }
}

void GameSession::Update(ENetHost* host)
{
    if (finished) return;
    BroadcastGameState(host);
}

void GameSession::OnReceive(ENetPeer* peer, ENetPacket* packet)
{
    if (packet->dataLength < 1) return;

    PacketType type;
    std::memcpy(&type, packet->data, sizeof(PacketType));

    if (type == PacketType::PlayerInput && packet->dataLength >= sizeof(PlayerInputPacket))
    {
        PlayerInputPacket pkt{};
        std::memcpy(&pkt, packet->data, sizeof(pkt));

        int id = (peer == peers[0]) ? 0 : 1;
        players[id].x = pkt.x;
        players[id].y = pkt.y;
        players[id].z = pkt.z;
    }
}

void GameSession::OnDisconnect(ENetPeer* peer)
{
    std::cout << "[GameSession] プレイヤー切断\n";
    finished = true;
}

bool GameSession::HasPeer(ENetPeer* peer) const
{
    return peers[0] == peer || peers[1] == peer;
}

bool GameSession::IsFinished() const
{
    return finished;
}

void GameSession::BroadcastGameState(ENetHost* host)
{
    GameStatePacket pkt{};
    pkt.p0x = players[0].x; pkt.p0y = players[0].y; pkt.p0z = players[0].z;
    pkt.p1x = players[1].x; pkt.p1y = players[1].y; pkt.p1z = players[1].z;
    pkt.p0hp = players[0].hp;
    pkt.p1hp = players[1].hp;

    for (int i = 0; i < 2; i++)
    {
        ENetPacket* ep = enet_packet_create(&pkt, sizeof(pkt), ENET_PACKET_FLAG_UNSEQUENCED);
        enet_peer_send(peers[i], 0, ep);
    }
}
