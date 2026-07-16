/**
 * @file NetWorkManager.cpp
 * @brief NetworkManager の実装。ゲームサーバーへの接続・送受信を管理する。
 */
#include "NetworkManager.h"
#include "Debug.h"
#include <cstring>
#include<chrono>

static double NowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}


NetworkManager::~NetworkManager()
{
    Disconnect();
}

bool NetworkManager::ConnectToGameServer(const char* ip, uint16_t port)
{
    host = enet_host_create(nullptr, 1, 1, 0, 0);
    if (!host)
    {
        Debug::Log("[NetworkManager] ENetHost の作成に失敗しました");
        return false;
    }

    ENetAddress address{};
    enet_address_set_host(&address, ip);
    address.port = port;

    peer = enet_host_connect(host, &address, 1, 0);
    if (!peer)
    {
        Debug::Log("[NetworkManager] GameServer への接続に失敗しました");
        return false;
    }

    Debug::Log("[NetworkManager] GameServer に接続中: " + std::string(ip));
    return true;
}

void NetworkManager::Disconnect()
{
    if (peer)
    {
        enet_peer_disconnect(peer, 0);
        peer = nullptr;
    }
    if (host)
    {
        // 残留パケットを破棄してからホストを解放する
        ENetEvent event;
        while (enet_host_service(host, &event, 0) > 0)
        {
            if (event.type == ENET_EVENT_TYPE_RECEIVE)
                enet_packet_destroy(event.packet);
        }
        enet_host_destroy(host);
        host = nullptr;
    }
    connected = false;
}

void NetworkManager::Update()
{
    if (!host) return;

    ENetEvent event{};
    while (enet_host_service(host, &event, 0) > 0)
    {
        switch (event.type)
        {
        case ENET_EVENT_TYPE_CONNECT:
            peer = event.peer;
            connected = true;
            Debug::Log("[NetworkManager] GameServer に接続しました");
            if (onPeerConnected) onPeerConnected();
            break;

        case ENET_EVENT_TYPE_RECEIVE:
            bwBytesAccum += event.packet->dataLength;
            pktAccum++;
            DispatchPacket(event.packet->data, event.packet->dataLength);
            enet_packet_destroy(event.packet);
            break;

        case ENET_EVENT_TYPE_DISCONNECT:
            connected = false;
            peer = nullptr;
            Debug::Log("[NetworkManager] GameServer から切断されました");
            if (onPeerDisconnected) onPeerDisconnected();
            break;

        default:
            break;
        }
    }
    double now = NowMs();
    if (bwWindowStartMs == 0) bwWindowStartMs = now;
    if (now - bwWindowStartMs >= 1000.0)
    {
        bandwidthKBps = bwBytesAccum / 1024.0;
        pktPerSec = pktAccum;
        bwBytesAccum = 0; pktAccum = 0; bwWindowStartMs = now;
    }
}

uint32_t NetworkManager::GetRTT() const
{
    return peer ? peer->roundTripTime : 0;
}

void NetworkManager::SendNetSim(uint8_t targetID, bool enabled, uint32_t latencyMs, uint32_t jitterMs, uint32_t lossPct)
{
    NetSimPacket p{};
    p.targetID = targetID;
    p.enabled = enabled ? 1 : 0;
    p.latencyMs = latencyMs; p.jitterMs = jitterMs; p.lossPct = lossPct;
    SendRaw(&p, sizeof(p), true);
}



void NetworkManager::SendRaw(const void* data, size_t size, bool reliable)
{
    if (!peer || !connected) return;
    uint32_t flags = reliable ? ENET_PACKET_FLAG_RELIABLE : 0;
    ENetPacket* packet = enet_packet_create(data, size, flags);
    enet_peer_send(peer, 0, packet);
}

void NetworkManager::DispatchPacket(const uint8_t* data, size_t size)
{
    if (size == 0) return;

    PacketType type = static_cast<PacketType>(data[0]);

    switch (type)
    {
    case PacketType::GameStart:
        if (size >= sizeof(GameStartPacket) && onGameStart)
        {
            GameStartPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onGameStart(p.playerID);
        }
        break;

    case PacketType::GameState:
        if (size >= sizeof(GameStatePacket) && onGameState)
        {
            GameStatePacket p{};
            std::memcpy(&p, data, sizeof(p));
            onGameState(p);
        }
        break;

    case PacketType::HitResult:
        if (size >= sizeof(HitResultPacket) && onHitResult)
        {
            HitResultPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onHitResult(p);
        }
        break;

    case PacketType::GameEnd:
        if (size >= sizeof(GameEndPacket) && onGameEnd)
        {
            GameEndPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onGameEnd(p.winnerID);
        }
        break;

    case PacketType::RoundEnd:
        if (size >= sizeof(RoundEndPacket) && onRoundEnd)
        {
            RoundEndPacket pkt{};
            std::memcpy(&pkt, data, sizeof(pkt));
            onRoundEnd(pkt.roundWinnerID, pkt.p0Rounds, pkt.p1Rounds);
        }
        break;
    case PacketType::RoundStart:
        if (onRoundStart) onRoundStart();
        break;
    case PacketType::MapData:
        if (size >= sizeof(MapDataPacket) && onMapData) 
        {
            MapDataPacket p{}; std::memcpy(&p, data, sizeof(p)); onMapData(p);
        }
        break;
    default:
        break;
    }
}

void NetworkManager::SendPlayerInput(uint32_t seq, uint32_t timestamp,
    float x, float y, float z,
    float velX, float velY, float velZ)
{
    PlayerInputPacket p{};
    p.seq = seq;
    p.timestamp = timestamp;
    p.x = x; p.y = y; p.z = z;
    p.velX = velX; p.velY = velY; p.velZ = velZ;
    SendRaw(&p, sizeof(p), false);
}

void NetworkManager::SendShootInput(uint32_t timestamp,
    float ox, float oy, float oz,
    float dx, float dy, float dz, float speed,
    uint32_t bufferDelayMs)
{
    ShootInputPacket p{};
    p.timestamp = timestamp;
    p.originX = ox; p.originY = oy; p.originZ = oz;
    p.dirX = dx; p.dirY = dy; p.dirZ = dz;
    p.speed = speed;
    p.bufferDelayMs = bufferDelayMs;
    SendRaw(&p, sizeof(p), true);
}

ENetHost* NetworkManager::CreateMatchmakingHost()
{
    matchHost = enet_host_create(nullptr, 1, 2, 0, 0);
    return matchHost;
}

void NetworkManager::DestroyMatchmakingHost()
{
    if (matchHost)
    {
        enet_host_destroy(matchHost);
        matchHost = nullptr;
    }
}

bool NetworkManager::IsConnected() const
{
    return connected;
}

void NetworkManager::SendMapSelect(uint8_t patternID)
{
    MapSelectPacket p{}; p.patternID = patternID; SendRaw(&p, sizeof(p), true);
}
