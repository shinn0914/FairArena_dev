#include"NetworkManager.h"
#include "Debug.h"
#include <cstring>

NetworkManager::~NetworkManager()
{
    Disconnect();
}

bool NetworkManager::StartHost(uint16_t port)
{

    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = port;

    host = enet_host_create(&address, 1, 2, 0, 0);
    if (!host)
    {
        Debug::Log("Host create failed");
        return false;
    }

    role = NetworkRole::Host;
    Debug::Log("Host started on port " + std::to_string(port));
    return true;
}

bool NetworkManager::ConnectToHost(const char* ip, uint16_t port)
{

    host = enet_host_create(nullptr, 1, 2, 0, 0);
    if (!host)
    {
        Debug::Log("Client host create failed");
        return false;
    }

    ENetAddress address{};
    enet_address_set_host(&address, ip);
    address.port = port;

    peer = enet_host_connect(host, &address, 2, 0);
    if (!peer)
    {
        Debug::Log("Connect failed");
        return false;
    }

    role = NetworkRole::Client;
    Debug::Log("Connecting to " + std::string(ip));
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
        // 残存パケットを全て破棄してからホストを破棄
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
    role = NetworkRole::None;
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
            Debug::Log("Peer connected");
            if (onPeerConnected) onPeerConnected();
            break;

        case ENET_EVENT_TYPE_RECEIVE:
            DispatchPacket(
                event.packet->data,
                event.packet->dataLength);
            enet_packet_destroy(event.packet);
            break;

        case ENET_EVENT_TYPE_DISCONNECT:
            connected = false;
            peer = nullptr;
            Debug::Log("Peer disconnected");
            if (onPeerDisconnected) onPeerDisconnected();
            break;

        default:
            break;
        }
    }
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
    case PacketType::PlayerState:
        if (size >= sizeof(PlayerStatePacket) && onPlayerState)
        {
            PlayerStatePacket p{};
            std::memcpy(&p, data, sizeof(p));
            onPlayerState(p);
        }
        break;

    case PacketType::ShootEvent:
        if (size >= sizeof(ShootEventPacket) && onShootEvent)
        {
            ShootEventPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onShootEvent(p);
        }
        break;

    case PacketType::DamageEvent:
        if (size >= sizeof(DamageEventPacket) && onDamageEvent)
        {
            DamageEventPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onDamageEvent(p);
        }
        break;

    case PacketType::DeadEvent:
        if (onDeadEvent) onDeadEvent();
        break;

    case PacketType::GameStart:
        if (onGameStart) onGameStart();
        break;

    case PacketType::GameEnd:
        if (size >= sizeof(GameEndPacket) && onGameEnd)
        {
            GameEndPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onGameEnd(p.hostWin);
        }
        break;

    default:
        break;
    }
}

void NetworkManager::SendPlayerState(
    float x, float y, float z,
    float velX, float velY, float velZ)
{
    PlayerStatePacket p{};
    p.x = x; p.y = y; p.z = z;
    p.velX = velX; p.velY = velY; p.velZ = velZ;
    SendRaw(&p, sizeof(p), false);   // 位置は非信頼送信(UDP)
}

void NetworkManager::SendShootEvent(
    float ox, float oy, float oz,
    float dx, float dy, float dz, float speed)
{
    ShootEventPacket p{};
    p.originX = ox; p.originY = oy; p.originZ = oz;
    p.dirX = dx; p.dirY = dy; p.dirZ = dz;
    p.speed = speed;
    SendRaw(&p, sizeof(p), true);    // 射撃は信頼送信
}

void NetworkManager::SendDamageEvent(int damage, bool isHeadshot)
{
    DamageEventPacket p{};
    p.damage = damage;
    p.isHeadshot = isHeadshot;
    SendRaw(&p, sizeof(p), true);
}

void NetworkManager::SendDeadEvent()
{
    DeadEventPacket p{};
    SendRaw(&p, sizeof(p), true);
}

void NetworkManager::SendGameStart()
{
    GameStartPacket p{};
    SendRaw(&p, sizeof(p), true);
}

void NetworkManager::SendGameEnd(bool hostWin)
{
    GameEndPacket p{};
    p.hostWin = hostWin;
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
