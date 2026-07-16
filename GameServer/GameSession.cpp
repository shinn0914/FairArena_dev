/**
 * @file GameSession.cpp
 * @brief GameSession の実装。入力受信・当たり判定・勝敗判定を行う。
 */
#include "GameSession.h"
#include "Packets.h"
#include"Fixed.h"
#include <enet/enet.h>
#include <cstring>
#include <iostream>
#include<chrono>
#include<cmath>
#include<cstdlib>


 /// @brief 胴体被弾時のダメージ量
static constexpr int BODY_DAMAGE = 10;

/// @brief 頭部被弾時のダメージ量
static constexpr int HEAD_DAMAGE = 30;

/// @brief 弾の最大飛距離
static constexpr float BULLET_MAX_DIST = 100.0f;

/// @brief サーバーの単調時計の現在時刻(ms)。ラグ補償の基準時刻。
static double NowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

GameSession::GameSession(ENetPeer* p0, ENetPeer* p1)
{
    peers[0] = p0;
    peers[1] = p1;
}

void GameSession::Start()
{
    // 初期スポーン位置を設定
    players[0].x = 0.0f; players[0].y = -1.0f; players[0].z = -15.0f;
    players[1].x = 0.0f; players[1].y = -1.0f; players[1].z = 15.0f;
    players[0].UpdateColliders();
    players[1].UpdateColliders();

    for (uint8_t i = 0; i < 2; i++)
    {
        GameStartPacket pkt{};
        pkt.playerID = i;
        ENetPacket* ep = enet_packet_create(&pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);
        enet_peer_send(peers[i], 0, ep);
        std::cout << "[GameSession] GameStart 送信 playerID=" << (int)i << "\n";
    }

    activePattern = (uint8_t)(rand() % MapPatternCount());
    ApplyMapPattern(activePattern);
    BroadcastMapData();
}

void GameSession::Update(ENetHost* host)
{
    if (finished) return;
    // インターバル中
    if (inInterval)
    {
        intervalTimer += 1.0f / 60.0f; // 60tick/秒前提
        if (intervalTimer >= INTERVAL_TIME)
        {
            players[0].hp = 100; players[0].alive = true;
            players[0].x = 0.0f; players[0].y = -1.0f; players[0].z = -15.0f;
            players[1].hp = 100; players[1].alive = true;
            players[1].x = 0.0f; players[1].y = -1.0f; players[1].z = 15.0f;
            players[0].UpdateColliders();
            players[1].UpdateColliders();
            inInterval = false;
            atdDeltaMs = 0.0;
            interacting = false;
            delayQueue[0].clear();
            delayQueue[1].clear();
            // ラウンド開始を通知し、両クライアントの入力凍結を解除する
            RoundStartPacket startPkt{};
            for (auto p : peers)
            {
                ENetPacket* ep = enet_packet_create(
                    &startPkt, sizeof(startPkt), ENET_PACKET_FLAG_RELIABLE);
                enet_peer_send(p, 0, ep);
            }
        }
        return;
    }
    UpdateAdaptiveTimeDelay();
    BroadcastGameState(host);
}

void GameSession::OnReceive(ENetPeer* peer, ENetPacket* packet)
{
    PacketType type;
    std::memcpy(&type, packet->data, sizeof(PacketType));
    int senderID = (peer == peers[0]) ? 0 : 1;
    int targetID = 1 - senderID;

    if (type == PacketType::NetSim
        && packet->dataLength >= sizeof(NetSimPacket))
    {
        NetSimPacket pkt{};
        std::memcpy(&pkt, packet->data, sizeof(pkt));
        int t = pkt.targetID & 1;
        simLatencyMs[t] = pkt.enabled ? (float)pkt.latencyMs : 0.0f;
        simJitterMs[t] = pkt.enabled ? (float)pkt.jitterMs : 0.0f;
        simLossPct[t] = pkt.enabled ? (float)pkt.lossPct : 0.0f;
        // 対象は片方のみ劣化させる（非対称を作るため相手はクリア）
        simLatencyMs[1 - t] = simJitterMs[1 - t] = simLossPct[1 - t] = 0.0f;
        return;
    }

    if (type == PacketType::MapSelect && packet->dataLength >= sizeof(MapSelectPacket)) {
        MapSelectPacket pkt{}; std::memcpy(&pkt, packet->data, sizeof(pkt));
        ApplyMapPattern(pkt.patternID);
        BroadcastMapData();
        return;
    }

    if (inInterval) return; // NetSim 以外はインターバル中無視

    if (packet->dataLength < 1) return;

    if (type == PacketType::PlayerInput
        && packet->dataLength >= sizeof(PlayerInputPacket))
    {
        PlayerInputPacket pkt{};
        std::memcpy(&pkt, packet->data, sizeof(pkt));

        // 古いパケットは破棄（シーケンス番号チェック）
        if (pkt.seq <= players[senderID].lastSeq) return;
        players[senderID].lastSeq = pkt.seq;

        players[senderID].x = pkt.x;
        players[senderID].y = pkt.y;
        players[senderID].z = pkt.z;
        players[senderID].UpdateColliders();
        players[senderID].SaveHistory(NowMs());
    }
    else if (type == PacketType::ShootInput
        && packet->dataLength >= sizeof(ShootInputPacket))
    {
        ShootInputPacket pkt{};
        std::memcpy(&pkt, packet->data, sizeof(pkt));

        if (!players[targetID].alive) return;

        // 撃った側が「見ていた瞬間」をサーバー時計で逆算
        double rewindTime = NowMs()
            - RewindRttMs(senderID)   // 回線遅延(RTT, ms)
            - (double)pkt.bufferDelayMs;     // 補間遅延(ms)

        // ラグ補償: その時刻の相手位置に巻き戻して判定
        float savedX = players[targetID].x;
        float savedY = players[targetID].y;
        float savedZ = players[targetID].z;

        PositionSnapshot snap = players[targetID].GetPositionAt(rewindTime);
        players[targetID].x = snap.x;
        players[targetID].y = snap.y;
        players[targetID].z = snap.z;
        players[targetID].UpdateColliders();

        bool headshot = players[targetID].headAabb.Intersects(
            pkt.originX, pkt.originY, pkt.originZ,
            pkt.dirX, pkt.dirY, pkt.dirZ,
            BULLET_MAX_DIST);

        bool bodyshot = !headshot && players[targetID].bodyAabb.Intersects(
            pkt.originX, pkt.originY, pkt.originZ,
            pkt.dirX, pkt.dirY, pkt.dirZ,
            BULLET_MAX_DIST);

        // 判定後に現在位置に戻す
        players[targetID].x = savedX;
        players[targetID].y = savedY;
        players[targetID].z = savedZ;
        players[targetID].UpdateColliders();

        if (!headshot && !bodyshot) return;

        int damage = headshot ? HEAD_DAMAGE : BODY_DAMAGE;
        players[targetID].hp -= damage;
        if (players[targetID].hp < 0) players[targetID].hp = 0;

        // HitResult を両クライアントに送信
        HitResultPacket hitPkt{};
        hitPkt.targetID = static_cast<uint8_t>(targetID);
        hitPkt.damage = damage;
        hitPkt.isHeadshot = headshot;
        hitPkt.remainingHP = players[targetID].hp;

        for (int i = 0; i < 2; i++)
        {
            ENetPacket* ep = enet_packet_create(
                &hitPkt, sizeof(hitPkt), ENET_PACKET_FLAG_RELIABLE);
            enet_peer_send(peers[i], 0, ep);
        }

        std::cout << "[GameSession] HitResult target=" << targetID
            << " damage=" << damage
            << " headshot=" << headshot
            << " hp=" << players[targetID].hp << "\n";

        // GameEnd の代わりに RoundEnd 処理
        if (players[targetID].hp == 0)
        {
            players[targetID].alive = false;

            uint8_t winnerID = senderID;
            if (winnerID == 0) p0Rounds++; else p1Rounds++;

            // RoundEnd パケット送信
            RoundEndPacket roundPkt{};
            roundPkt.roundWinnerID = winnerID;
            roundPkt.p0Rounds = p0Rounds;
            roundPkt.p1Rounds = p1Rounds;
            for (auto p : peers)
            {
                ENetPacket* ep = enet_packet_create(&roundPkt, sizeof(roundPkt), ENET_PACKET_FLAG_RELIABLE);
                enet_peer_send(p, 0, ep);
            }

            // 10ラウンド達したら GameEnd
            if (p0Rounds >= MAX_ROUNDS || p1Rounds >= MAX_ROUNDS)
            {
                GameEndPacket endPkt{};
                endPkt.winnerID = winnerID;
                for (auto p : peers)
                {
                    ENetPacket* ep = enet_packet_create(&endPkt, sizeof(endPkt), ENET_PACKET_FLAG_RELIABLE);
                    enet_peer_send(p, 0, ep);
                }
                return;
            }

            // インターバル開始
            inInterval = true;
            intervalTimer = 0.0f;
        }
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
    pkt.lastSeq0 = players[0].lastSeq;
    pkt.lastSeq1 = players[1].lastSeq;
    pkt.p0x = players[0].x; pkt.p0y = players[0].y; pkt.p0z = players[0].z;
    pkt.p1x = players[1].x; pkt.p1y = players[1].y; pkt.p1z = players[1].z;
    pkt.p0hp = players[0].hp;
    pkt.p1hp = players[1].hp;
    pkt.atdDeltaMs = (uint32_t)atdDeltaMs;
    pkt.atdInteracting = interacting ? 1 : 0;
    pkt.atdFasterID = (uint8_t)fasterID;
    pkt.seq = ++gameStateSeq;


    // 遅い側：即時送信
    double now = NowMs();
    for (int i = 0; i < 2; ++i)
    {
        // パケットロス
        if (simLossPct[i] > 0.0f && (rand() % 100) < (int)simLossPct[i]) continue;
        // 遅延 = ATD（速い側のみ）＋ sim latency ＋ sim jitter
        double jit = (simJitterMs[i] > 0.0f) ? (rand() % ((int)simJitterMs[i] + 1)) : 0.0;
        double delay = (i == fasterID ? atdDeltaMs : 0.0) + simLatencyMs[i] + jit;
        delayQueue[i].push_back({ pkt, now + delay });
    }
    for (int i = 0; i < 2; ++i)
    {
        while (!delayQueue[i].empty() && delayQueue[i].front().sendAtMs <= now)
        {
            ENetPacket* ep = enet_packet_create(
                &delayQueue[i].front().pkt, sizeof(GameStatePacket), ENET_PACKET_FLAG_UNSEQUENCED);
            enet_peer_send(peers[i], 0, ep);
            delayQueue[i].pop_front();
        }
    }
}

void GameSession::UpdateAdaptiveTimeDelay()
{
    const double tickMs = 1000.0 / 60.0;

    // 速い側（RTT小）を判定
    fasterID = (DownLatencyMs(0) <= DownLatencyMs(1)) ? 0 : 1;


    float dx = players[0].x - players[1].x;
    float dz = players[0].z - players[1].z;
    float dist = std::sqrt(dx * dx + dz * dz);
    bool interact = (dist <= ENGAGE_RANGE) && !RayBlocked(0, 1);  // 距離＋視線
    if (interact)
    {
        interacting = true;
        interactTimerMs = ATD_HYSTERESIS_MS;
    }
    else if (interacting)
    {
        interactTimerMs -= tickMs;
        if (interactTimerMs <= 0.0) interacting = false;
    }
    // Δ目標：交戦中は片道latency差、非交戦は0
    double targetDelta = 0.0;
    if (interacting)
    {
        targetDelta = DownLatencyMs(1 - fasterID) - DownLatencyMs(fasterID); // down-link差
        if (targetDelta > ATD_MAX_MS) targetDelta = ATD_MAX_MS;
        if (targetDelta < 0.0) targetDelta = 0.0;
    }

    // ramp（急変防止）
    double rampStep = tickMs * (ATD_MAX_MS / ATD_RAMP_MS);
    double diff = targetDelta - atdDeltaMs;
    if (diff > rampStep) diff = rampStep;
    if (diff < -rampStep) diff = -rampStep;
    atdDeltaMs += diff;
    if (atdDeltaMs < 0.0) atdDeltaMs = 0.0;
}

double GameSession::DownLatencyMs(int i) const
{
    return peers[i]->roundTripTime * 0.5 + simLatencyMs[i];
}
double GameSession::RewindRttMs(int i) const
{
    return (double)peers[i]->roundTripTime + simLatencyMs[i];
}

void GameSession::ApplyMapPattern(uint8_t id)
{
    activePattern = id;
    mapObstacles.clear();
    for (const MapObstacle& o : GetMapPattern(id))
        mapObstacles.push_back({
            Fixed::FromRaw(o.cx - o.hx).ToFloat(), Fixed::FromRaw(o.cy - o.hy).ToFloat(), Fixed::FromRaw(o.cz - o.hz).ToFloat(),
            Fixed::FromRaw(o.cx + o.hx).ToFloat(), Fixed::FromRaw(o.cy + o.hy).ToFloat(), Fixed::FromRaw(o.cz + o.hz).ToFloat() });
}

void GameSession::BroadcastMapData()
{
    MapDataPacket pkt{};
    pkt.patternID = activePattern;
    const auto& obs = GetMapPattern(activePattern);
    pkt.count = (uint8_t)(obs.size() < MAX_OBSTACLES ? obs.size() : MAX_OBSTACLES);
    for (int i = 0; i < pkt.count; ++i) pkt.obstacles[i] = obs[i];
    for (auto p : peers) {
        ENetPacket* ep = enet_packet_create(&pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);
        enet_peer_send(p, 0, ep);
    }
}

bool GameSession::RayBlocked(int a, int b) const
{
    float ox = players[a].x, oy = players[a].y + 1.2f, oz = players[a].z; // 胸の高さ
    float ex = players[b].x, ey = players[b].y + 1.2f, ez = players[b].z;
    float dx = ex - ox, dy = ey - oy, dz = ez - oz;
    float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist < 1e-3f) return false;
    dx /= dist; dy /= dist; dz /= dist;
    for (const AABB& o : mapObstacles)
        if (o.Intersects(ox, oy, oz, dx, dy, dz, dist)) return true;
    return false;
}
