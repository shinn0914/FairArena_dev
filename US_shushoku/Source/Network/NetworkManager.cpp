/**
 * @file NetWorkManager.cpp
 * @brief NetworkManager の実装。ゲームサーバーへの接続・送受信を管理する。
 */
#include "Network/NetworkManager.h"
#include "App/Debug.h"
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

bool NetworkManager::ConnectToGameServer()
{
    if (gameHost.empty() || gamePort == 0)
    {
        Debug::Log("[NetworkManager] 繋ぐゲームサーバーが決まっていません");
        return false;
    }
    // 再接続で二重に作らないよう、古いホストを畳んでから作り直す
    if (host)
    {
        enet_host_destroy(host);
        host = nullptr;
        peer = nullptr;
        connected = false;
    }
    host = enet_host_create(nullptr, 1, 1, 0, 0);
    if (!host)
    {
        Debug::Log("[NetworkManager] ENetHost の作成に失敗しました");
        return false;
    }

    ENetAddress address{};
    enet_address_set_host(&address, gameHost.c_str());
    address.port = gamePort;

    peer = enet_host_connect(host, &address, 1, 0);
    if (!peer)
    {
        Debug::Log("[NetworkManager] GameServer への接続に失敗しました");
        return false;
    }

    Debug::Log("[NetworkManager] GameServer に接続中: " + gameHost + ":" + std::to_string(gamePort));
    return true;
}

void NetworkManager::SetSessionKey(uint64_t sessionID, uint64_t token,
    const std::string& host_, uint16_t port_)
{
    joinSessionID = sessionID;
    joinToken = token;
    gameHost = host_;
    gamePort = port_;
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
        {
            peer = event.peer;
            connected = true;
            // 数秒の瞬断で切断扱いにしない。ENet は再送で信頼パケットを保持する
            enet_peer_timeout(event.peer, 32, 8000, 20000);
            // 接続したら即座に名乗る。これが無いとサーバーはスロットを決められない
            JoinSessionPacket jp{};
            jp.sessionID = joinSessionID;
            jp.token = joinToken;
            SendRaw(&jp, sizeof(jp), true);   // 信頼パケットで送る
            Debug::Log("[NetworkManager] GameServer に接続しました");
            if (onPeerConnected) onPeerConnected();
            break;
        }
        case ENET_EVENT_TYPE_RECEIVE:
        {
            bwBytesAccum += event.packet->dataLength;
            pktAccum++;
            DispatchPacket(event.packet->data, event.packet->dataLength);
            enet_packet_destroy(event.packet);
            break;
        }
        case ENET_EVENT_TYPE_DISCONNECT:
        {
            connected = false;
            peer = nullptr;
            Debug::Log("[NetworkManager] GameServer から切断されました");
            if (onPeerDisconnected) onPeerDisconnected();
            break;
        }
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

void NetworkManager::SendNetSim(uint8_t targetID, bool enabled,
    uint32_t downLatencyMs, uint32_t downJitterMs, uint32_t downLossPct,
    uint32_t upLatencyMs, uint32_t upJitterMs, uint32_t upLossPct)
{
    NetSimPacket p{};
    p.targetID = targetID;
    p.enabled = enabled ? 1 : 0;
    p.downLatencyMs = downLatencyMs; p.downJitterMs = downJitterMs; p.downLossPct = downLossPct;
    p.upLatencyMs = upLatencyMs;     p.upJitterMs = upJitterMs;     p.upLossPct = upLossPct;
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
            onGameStart(p.playerID, p.mode, p.graceMs);
        }
        break;

    case PacketType::GameState:
        // 人数分だけ届く。人数が上限以下で、長さがぴったりのときだけ使う
        // （構造体は最大人数分の大きさなので、短い分は 0 のまま）
        if (size >= GAME_STATE_HEADER_SIZE && onGameState)
        {
            GameStatePacket p{};
            std::memcpy(&p, data, size < sizeof(p) ? size : sizeof(p));
            if (p.playerCount <= MAX_PLAYERS && size == GameStateWireSize(p.playerCount))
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
            onGameEnd(p.winnerTeam);
        }
        break;

    case PacketType::RoundEnd:
        if (size >= sizeof(RoundEndPacket) && onRoundEnd)
        {
            RoundEndPacket pkt{};
            std::memcpy(&pkt, data, sizeof(pkt));
            onRoundEnd(pkt.roundWinnerTeam, pkt.teamRounds, pkt.intervalMs);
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
    case PacketType::PeerStatus:
        if (size >= sizeof(PeerStatusPacket) && onPeerStatus)
        {
            PeerStatusPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onPeerStatus(p.disconnected != 0, p.graceRemainMs);
        }
        break;
    case PacketType::ResumeSession:
        if (size >= sizeof(ResumeSessionPacket) && onResumeSession)
        {
            ResumeSessionPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onResumeSession(p.playerID, p.mode, p.teamRounds, p.graceMs);
        }
        break;
    case PacketType::MatchCancelled:
        if (size >= sizeof(MatchCancelledPacket) && onMatchCancelled)
        {
            MatchCancelledPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onMatchCancelled(p.reason);
        }
        break;
    default:
        break;
    }
}

void NetworkManager::SendPlayerInput(uint32_t tick, const uint8_t b[3],
    const uint16_t y[3], const uint16_t pi[3], uint16_t bufTicks,
    const uint32_t view[3])
{
    PlayerInputPacket p{};
    p.tick = tick; p.bufferTicks = bufTicks;
    for (int i = 0; i < 3; ++i)
    {
        p.buttons[i] = b[i]; p.yaw[i] = y[i]; p.pitch[i] = pi[i];
        p.viewTick[i] = view[i];
    }
    SendRaw(&p, sizeof(p), false);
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
