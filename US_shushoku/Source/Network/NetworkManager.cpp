/**
 * @file NetWorkManager.cpp
 * @brief NetworkManager の実装。ゲームサーバーへの接続・送受信を管理する。
 */
#include "Network/NetworkManager.h"
#include "Net/SignKeys.h"
#include "Net/ClientStats.h"
#include "Network/RelayRoute.h"
#include "Net/RelayFrame.h"   // 中継を開き直すか（A3）
#include "App/Debug.h"
#include <cstring>
#include <cmath>
#include<chrono>
#include <atomic>
#include <ws2ipdef.h>
#include <iphlpapi.h>   // NotifyIpInterfaceChange
#pragma comment(lib, "iphlpapi.lib")

static double NowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

namespace
{
    /// @brief ENet の intercept は呼び出し元を渡さないので、ゲームサーバーとつないでいる NetworkManager をここで覚える（1つだけ）
    NetworkManager* g_interceptOwner = nullptr;

    /// @brief Windows のネットワークの変化の知らせ（N3）。知らせは別のスレッドで来るので、印だけ付けて Update で見る
    std::atomic<bool> g_netChanged{ false };
    HANDLE g_netNotify = nullptr;

    void WINAPI OnIpInterfaceChange(PVOID, PMIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE)
    {
        g_netChanged = true;
    }
}


NetworkManager::~NetworkManager()
{
    Disconnect();
    if (g_interceptOwner == this) g_interceptOwner = nullptr;
    if (g_netNotify)
    {
        CancelMibChangeNotify2(g_netNotify);
        g_netNotify = nullptr;
    }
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
    // 引っ越し（N3）：サーバーからの問いを ENet より先に受ける。ネットワークの変化の知らせも受ける（1回だけ頼む）
    host->intercept = &NetworkManager::Intercept;
    g_interceptOwner = this;
    migrate.Reset();
    if (!g_netNotify) NotifyIpInterfaceChange(AF_UNSPEC, OnIpInterfaceChange, nullptr, FALSE, &g_netNotify);

    // 中継のときは、つなぐ先が手元の橋の口になる
    ENetAddress address{};
    if (!RelayRoute::Resolve(gameHost, gamePort, address, trustDevKey))
    {
        Debug::Log("[NetworkManager] GameServer への道が決まりません");
        return false;
    }
    channel.Reset();

    peer = enet_host_connect(host, &address, 1, 0);
    if (!peer)
    {
        Debug::Log("[NetworkManager] GameServer への接続に失敗しました");
        return false;
    }

    Debug::Log("[NetworkManager] GameServer に接続中: " + gameHost + ":" + std::to_string(gamePort));
    return true;
}

void NetworkManager::SetSessionKey(uint64_t sessionID, const uint8_t* token,
    const std::string& host_, uint16_t port_)
{
    joinSessionID = sessionID;
    std::memcpy(joinToken, token, SESSION_TOKEN_BYTES);
    gameHost = host_;
    gamePort = port_;
    leaveOnJoin = false;   // 新しい試合（または復帰）では、まず戻る形で名乗る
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
    channel.Reset();
    migrate.Reset();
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
            // ENet の絞りを切る。RTT が跳ねるたびに、信頼しないパケット（試合の状態・入力）を ENet が送る側で捨てないように。
            // この設定はゲームサーバーの peer にも伝わり、下りも絞られなくなる（N2b の比べっこで、中継の止まりの後に 13〜28% 捨てていた）
            enet_peer_throttle_configure(event.peer, ENET_PEER_PACKET_THROTTLE_INTERVAL, 0, 0);
            ResetNetStats();
            // 接続したらすぐ握手する。名乗る（JoinSession）のは握手が済んでから
            ClientHelloPacket hello{};
            if (channel.BeginClient(hello)) SendPlain(peer, &hello, sizeof(hello));
            Debug::Log("[NetworkManager] GameServer に接続しました");
            break;
        }
        case ENET_EVENT_TYPE_RECEIVE:
        {
            bwBytesAccum += event.packet->dataLength;   // 回線に流れた大きさ（包んだまま）で数える
            pktAccum++;
            if (!channel.IsSecure())
                HandleHello(event.packet->data, event.packet->dataLength);
            else if (SecureOpen(channel, event.packet) == SecureChannel::OpenResult::Ok)
            {
                migrate.NoteReceived();   // 引っ越しの途中なら、サーバーが新しい住所へ送り始めた印
                DispatchPacket(event.packet->data, event.packet->dataLength);
            }
            // ほどけないもの（書き換え・送り直し）は捨てる
            enet_packet_destroy(event.packet);
            break;
        }
        case ENET_EVENT_TYPE_DISCONNECT:
        {
            Debug::Log("[NetworkManager] GameServer から切断されました");
            OnConnectionLost();
            break;
        }
        default:
            break;
        }
    }

    // 引っ越し（N3）：試合中にサーバーから1秒返事が無い・ネットワークが変わったら、新しい住所をサーバーに知らせる
    if (g_netChanged.exchange(false)) migrate.Request();
    // 中継の WebSocket を開き直したら、RelayServer の UDP の口が変わる。返事が止まるのを待たずに知らせる
    const uint32_t opens = RelayRoute::BridgeOpenCount();
    if (opens != bridgeOpens)
    {
        if (bridgeOpens != 0) migrate.Request();
        bridgeOpens = opens;
    }
    if (connected && peer)
    {
        switch (migrate.Update(host, peer))
        {
        case MigrateClient::Event::Started:
            Debug::Log(migrate.StartedByRequest()
                ? "[NetworkManager] 中継を開き直した・ネットワークが変わったので、今の住所を知らせます（N3）"
                : "[NetworkManager] サーバーからの返事が止まりました。今の住所を知らせます（N3）");
            relayReopenAsked = false;
            break;
        case MigrateClient::Event::Recovered:
            Debug::Log("[NetworkManager] 通信が戻りました（" + std::to_string((int)migrate.ElapsedMs()) + "ms）");
            break;
        case MigrateClient::Event::GaveUp:
            Debug::Log("[NetworkManager] 3秒で通信が戻らないので、つなぎ直します（A2）");
            // サーバーへは知らせない（届かない）。サーバーは、つなぎ直した JoinSession で古い接続を差し替える
            enet_peer_reset(peer);
            OnConnectionLost();
            break;
        default:
            break;
        }
        // 返事が止まったままなら、中継の TCP が送り直しの待ちで詰まっているかもしれない。開き直す（中継のときだけ）。
        // 止まってすぐではなく、引っ越しを始めて1秒たっても戻らないとき（A3。TCP が自分で戻るのを待つ）
        if (Relay::ShouldReopen(migrate.IsActive(), migrate.StartedByRequest(), relayReopenAsked, migrate.ElapsedMs()))
        {
            RelayRoute::ReopenBridgeForGame();
            relayReopenAsked = true;
        }
    }

    double now = NowMs();
    frameAccum++;   // GameScene が毎フレーム1回呼ぶので、1秒に呼ばれた回数が Client FPS になる
    if (bwWindowStartMs == 0) bwWindowStartMs = now;
    if (now - bwWindowStartMs >= 1000.0)
    {
        bandwidthKBps = bwBytesAccum / 1024.0;
        pktPerSec = pktAccum;
        clientFps = frameAccum * 1000.0 / (now - bwWindowStartMs);
        bwBytesAccum = 0; pktAccum = 0; frameAccum = 0; bwWindowStartMs = now;

        // 試合の状態が届いている間だけ、サーバーへも1秒ごとに送る（版6）
        if (statValid) SendClientStats();

        // --netlog：試合中だけ1秒に1行
        if (netLog.is_open() && statValid)
        {
            const NetStats s = GetNetStats();
            netLog << (now - netLogStartMs) / 1000.0 << "," << s.rttMs << "," << s.rttJitterMs << ","
                << s.arrivalJitterMs << "," << s.PacketLossPct() << "," << s.inLossPct << ","
                << s.outLossPct << "," << s.clientFps << "," << s.serverTickRate << ","
                << s.atdDelayMs << "," << pktPerSec << "," << bandwidthKBps << ","
                << netGapMaxMs << "," << netBurstMax << "\n";
            netLog.flush();   // 途中で落ちても、そこまでの記録は残す
        }
        netGapMaxMs = 0.0;   // 止まりの見分けは1秒ごとに数え直す
        netBurstMax = 0;
    }
}

uint32_t NetworkManager::GetRTT() const
{
    return peer ? peer->roundTripTime : 0;
}
NetworkManager::NetStats NetworkManager::GetNetStats() const
{
    NetStats s;
    s.rttMs = GetRTT();
    s.rttJitterMs = peer ? peer->roundTripTimeVariance : 0;
    s.arrivalJitterMs = statJitterMs;
    s.inLossPct = statLossPct;
    s.outLossPct = statOutLossPct;
    s.clientFps = clientFps;
    s.serverTickRate = statTickRate;
    s.atdDelayMs = statAtdMs;
    s.stateAgeMs = statValid ? NowMs() - statLastStateMs : 0.0;
    s.encrypted = channel.IsSecure();
    s.valid = statValid;
    return s;
}

void NetworkManager::SetNetLog(const std::string& path)
{
    netLog.open(path, std::ios::out | std::ios::trunc);
    if (!netLog)
    {
        Debug::Log("[NetworkManager] netlog を開けません: " + path);
        return;
    }
    netLogStartMs = NowMs();
    netLog << "time_s,rtt_ms,rtt_jitter_ms,arrival_jitter_ms,loss_pct,loss_in_pct,loss_out_pct,"
        "client_fps,server_tick_rate,fairness_delay_ms,pkt_per_s,kb_per_s,gap_max_ms,burst_max\n";
    Debug::Log("[NetworkManager] netlog: " + path);
}

void NetworkManager::OnConnectionLost()
{
    connected = false;
    peer = nullptr;
    channel.Reset();
    migrate.Reset();
    ResetNetStats();
    if (onPeerDisconnected) onPeerDisconnected();
}

int ENET_CALLBACK NetworkManager::Intercept(ENetHost* h, ENetEvent*)
{
    if (ClassifyMigrate(h->receivedData, h->receivedDataLength) != MigrateKind::Challenge) return 0;
    NetworkManager* self = g_interceptOwner;
    if (self && self->host == h && self->peer) self->migrate.AnswerChallenge(h, self->peer);
    return 1;   // 問いは ENet に渡さない
}

void NetworkManager::DevRebindSocket()
{
    if (host && RebindHostSocket(host))
        Debug::Log("[NetworkManager] 試験：UDP の口を作り直しました（N3。止まらずに続けば引っ越しが効いている）");
}

void NetworkManager::ResetNetStats()
{
    statValid = false;
    statJitterMs = 0.0;
    statRecv = 0;
    statLost = 0;
    statLossPct = 0.0;
    statOutLossPct = 0;
    statAtdMs = 0;
    statTickSum = 0;
    statTickTimeMs = 0.0;
    statTickRate = 0.0;
    netGapMaxMs = 0.0;
    netBurstRun = 0;
    netBurstMax = 0;
}

void NetworkManager::UpdateNetStats(const GameStatePacket& p)
{
    const double now = NowMs();

    // 揺れ（RFC 3550 の 6.4.1 と同じ形）。送った tick の間隔と、届いた時刻の間隔のずれをならす。
    // ATD が遅延をゆっくり変えても、パケットごとのずれは小さいのでほとんど数えない。
    // 順番が入れ替わって古い tick が後から届いたものは数えない（GameState は順番を保証しない送り方）
    const bool newer = !statValid || p.serverTick > statLastTick;
    if (statValid && newer)
    {
        const double gap = now - statLastRecvMs;

        // --netlog の止まりの見分け：間隔は合間も切らずにそのまま、まとめて届いた数も数える。
        // 中継の止まりは「間隔が長い＋まとめて届く」、ラウンドの合間は「間隔が長い＋1つずつ」になる
        if (gap > netGapMaxMs) netGapMaxMs = gap;
        netBurstRun = (gap < BURST_SAME_MS) ? netBurstRun + 1 : 1;
        if (netBurstRun > netBurstMax) netBurstMax = netBurstRun;

        if (gap <= JITTER_GAP_MS)
        {
            const double d = gap - (double)(p.serverTick - statLastTick) * (1000.0 / 60.0);
            statJitterMs += (std::fabs(d) - statJitterMs) / 16.0;

            // Server Tick Rate：続けて届いている間だけ、進んだ tick と時間を足していく。
            // 合間と猶予の間はサーバーが tick を進めないので、その時間は数えない
            statTickSum += p.serverTick - statLastTick;
            statTickTimeMs += gap;
            if (statTickTimeMs >= 1000.0)
            {
                statTickRate = statTickSum * 1000.0 / statTickTimeMs;
                statTickSum = 0;
                statTickTimeMs = 0.0;
            }
        }
    }
    if (newer)
    {
        statLastTick = p.serverTick;
        statLastRecvMs = now;
    }

    // 下りのロス：受け手ごとの連番の抜けを、直近 LOSS_WINDOW 個ぶん数える。
    // 遅れて届いた古い連番は数えない（抜けとして数えた後なので、少し多めに出ることがある）
    if (!statValid) statRecv++;
    else if (p.seq > statLastSeq)
    {
        statLost += (int)(p.seq - statLastSeq - 1);
        statRecv++;
    }
    if (!statValid || p.seq > statLastSeq) statLastSeq = p.seq;
    if (statRecv + statLost >= LOSS_WINDOW)
    {
        statLossPct = 100.0 * statLost / (statRecv + statLost);
        statRecv = 0;
        statLost = 0;
    }

    statOutLossPct = p.outLossPct;
    statAtdMs = p.atdDeltaMs;
    statLastStateMs = now;
    statValid = true;
}

void NetworkManager::SendClientStats()
{
    const NetStats s = GetNetStats();
    ClientStatsValues v;
    v.rttMs = (float)s.rttMs;
    v.rttJitterMs = (float)s.rttJitterMs;
    v.arrivalJitterMs = (float)s.arrivalJitterMs;
    v.inLossPct = (float)s.inLossPct;
    v.fps = (float)s.clientFps;
    v.tickRate = (float)s.serverTickRate;
    v.flags = RelayRoute::UseRelay(RelayRoute::Target::Game) ? CLIENT_STATS_RELAY : 0;
    const ClientStatsPacket p = PackClientStats(v);
    SendRaw(&p, sizeof(p), false);   // 信頼しない送り方。1つ落ちても次の秒に届く
}

void NetworkManager::SendLeaveMatch(uint8_t reason)
{
    LeaveMatchPacket p{};
    p.reason = reason;
    SendRaw(&p, sizeof(p), true);
    // 届いてから切る（サーバーも受け取ったら切る）。切れたら onPeerDisconnected が来る
    if (peer && connected) enet_peer_disconnect_later(peer, 0);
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
    // 握手が済むまでは送らない（SecureSend が断る）
    if (!peer || !connected) return;
    SecureSend(peer, channel, data, size, reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
}

void NetworkManager::HandleHello(const uint8_t* data, size_t size)
{
    if (size >= 1 && data[0] == (uint8_t)SecurePacketType::ServerHello)
    {
        // 本番の鍵と、127.0.0.1 のゲームサーバーなら開発用の鍵を信じる（中継の橋の 127.0.0.1 ではなく、本当のサーバーの住所で決める）
        uint8_t trusted[MAX_TRUSTED_SIGN_KEYS][crypto_sign_PUBLICKEYBYTES];
        const size_t count = CollectTrustedSignKeys(trustDevKey, trusted, MAX_TRUSTED_SIGN_KEYS);
        const SecureChannel::HelloResult r = channel.FinishClient(data, size, trusted, count);
        if (r == SecureChannel::HelloResult::Ok)
        {
            // 握手が済んだので名乗る。これが無いとサーバーはスロットを決められない
            JoinSessionPacket jp{};
            jp.sessionID = joinSessionID;
            std::memcpy(jp.token, joinToken, SESSION_TOKEN_BYTES);
            jp.leave = leaveOnJoin ? 1 : 0;   // 切れた後に「抜ける」を選んだなら、戻らずに抜ける（版7）
            SendRaw(&jp, sizeof(jp), true);   // 信頼パケットで送る
            Debug::Log("[NetworkManager] GameServer と握手しました（暗号化）");
            if (onPeerConnected) onPeerConnected();
            return;
        }
        if (r == SecureChannel::HelloResult::BadVersion)
        {
            Debug::Log("[NetworkManager] GameServer の版が違います");
            if (onMatchCancelled) onMatchCancelled(CANCEL_VERSION);
        }
        else
        {
            // 偽のゲームサーバー、または通り道で握手を差し替えられた
            Debug::Log("[NetworkManager] GameServer の署名を確かめられませんでした。つなぎません");
        }
        enet_peer_disconnect(peer, 0);
        return;
    }
    // 版違い（新しいゲームサーバーが古いクライアントを断る）だけは暗号化されずに届く
    if (size >= 1 && (PacketType)data[0] == PacketType::MatchCancelled) DispatchPacket(data, size);
}

void NetworkManager::DispatchPacket(const uint8_t* data, size_t size)
{
    if (size == 0) return;
    demo.Record(data, size);   // --record：試合のパケットを、届いた時刻と一緒に書く

    PacketType type = static_cast<PacketType>(data[0]);

    switch (type)
    {
    case PacketType::GameStart:
        if (size >= sizeof(GameStartPacket))
        {
            GameStartPacket p{};
            std::memcpy(&p, data, sizeof(p));
            migrate.Begin(channel, joinSessionID, p.playerID);   // 席が決まったので、引っ越しができるようになる（N3）
            if (onGameStart) onGameStart(p.playerID, p.mode, p.graceMs);
        }
        break;

    case PacketType::GameState:
        // 人数分だけ届く。人数が上限以下で、長さがぴったりのときだけ使う
        // （構造体は最大人数分の大きさなので、短い分は 0 のまま）
        if (size >= GAME_STATE_HEADER_SIZE)
        {
            GameStatePacket p{};
            std::memcpy(&p, data, size < sizeof(p) ? size : sizeof(p));
            if (p.playerCount <= MAX_PLAYERS && size == GameStateWireSize(p.playerCount))
            {
                UpdateNetStats(p);
                if (onGameState) onGameState(p);
            }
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
        if (size >= sizeof(ResumeSessionPacket))
        {
            ResumeSessionPacket p{};
            std::memcpy(&p, data, sizeof(p));
            migrate.Begin(channel, joinSessionID, p.playerID);   // 戻った接続の鍵で、引っ越しができるようになる（N3）
            if (onResumeSession) onResumeSession(p.playerID, p.mode, p.teamRounds, p.graceMs);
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
    case PacketType::Kicked:
        if (size >= sizeof(KickedPacket) && onKicked)
        {
            KickedPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onKicked(p.reason);
        }
        break;
    case PacketType::PlayerConn:
        if (size >= sizeof(PlayerConnPacket) && onPlayerConn)
        {
            PlayerConnPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onPlayerConn(p.slot, p.state);
        }
        break;
    case PacketType::PlayerNames:
        if (size >= sizeof(PlayerNamesPacket) && onPlayerNames)
        {
            PlayerNamesPacket p{};
            std::memcpy(&p, data, sizeof(p));
            onPlayerNames(p);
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
