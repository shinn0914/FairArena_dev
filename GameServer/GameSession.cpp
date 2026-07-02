#include "GameSession.h"
#include "Packets.h"
#include <enet/enet.h>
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

        ENetPacket* enetPkt = enet_packet_create(
            &pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);

        enet_peer_send(peers[i], 0, enetPkt);
        std::cout << "[GameSession] GameStart 送信 playerID=" << (int)i << "\n";
    }
}

void GameSession::Update(ENetHost* host)
{
}

void GameSession::OnReceive(ENetPeer* peer, ENetPacket* packet)
{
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