/**
 * @file MatchMakingServer.cpp
 * @brief マッチメイキングサーバーのエントリーポイント。Linux 対応版。
 */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#define close(s)    closesocket(s)
#define sleep(s)    Sleep((s) * 1000)
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif
#include <enet/enet.h>
#include <iostream>
#include <vector>
#include <thread>
#include <atomic>
#include <cstring>
#include <cerrno>
#include <algorithm>   // std::remove_if
#include <chrono>      // 計測用
#include <cstdio>      // printf / fflush
#include<random>
#include "Net/MatchPackets.h"
#include "Net/MatchPacketType.h"

 /// @brief セッション用トークンを作る。決定論シムの NetRand は
 ///        シードから予測できるので使わない（スロット乗っ取りを防ぐ）。
static uint64_t MakeToken()
{
    static std::mt19937_64 rng(std::random_device{}());
    return rng();
}

 /// @brief クライアント向け ENet リスンポート
static constexpr uint16_t MATCHMAKING_PORT = 7778;

/// @brief 同時接続できるクライアントの最大数
static constexpr size_t MAX_CLIENTS = 400;

/// @brief LAN ブロードキャスト送信ポート
static constexpr uint16_t BROADCAST_PORT = 7779;

/// @brief ブロードキャスト識別文字列
static constexpr const char* BROADCAST_MSG = "MATCH_SERVER";

/// @brief GameServer の内部 TCP 通信ポート
static constexpr uint16_t INTERNAL_TCP_PORT = 7780;

/// @brief クライアントが繋ぐゲームサーバーのポート。MatchFound で知らせる
///        （S1 でゲームサーバーが名乗り出るようになったら、登録簿から取る）
static constexpr uint16_t GAME_PORT = 7777;

/// @brief 受け付けるクライアントの最小の版。S4 で古い版を残すときは、ここを下げる
static constexpr uint16_t MIN_CLIENT_VERSION = PROTOCOL_VERSION;

static std::atomic<bool>     g_running = true;

/// @brief セッション ID の上位32bit。起動した時刻（秒）を入れ、マッチングを
///        再起動しても、ゲームサーバーに残っている前の試合と番号が重ならないようにする
static uint64_t              g_sessionEpoch = 0;
/// @brief セッション ID の下位32bit（通し番号）
static std::atomic<uint32_t> g_sessionSeq = 1;

static uint64_t NextSessionID()
{
    return (g_sessionEpoch << 32) | (uint64_t)g_sessionSeq.fetch_add(1);
}

/**
 * @struct ClientInfo
 * @brief 接続してきたクライアントの情報。
 */
struct ClientInfo
{
    ENetPeer* peer;
    bool      ready;
    GameMode  mode = GameMode::Duel;   ///< 並んだモード（待ち行列を分けるのは S4）
};

/**
 * @brief 1 秒ごとに LAN ブロードキャストを送信するスレッド関数。
 */
void BroadcastThread()
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

    int broadcast = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST,
        (char*)&broadcast, sizeof(broadcast));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(BROADCAST_PORT);
    addr.sin_addr.s_addr = INADDR_BROADCAST;

    while (g_running)
    {
        sendto(sock, BROADCAST_MSG, strlen(BROADCAST_MSG), 0,
            (sockaddr*)&addr, sizeof(addr));
        sleep(1);
    }

    close(sock);
}

/**
 * @brief GameServer にセッション開始を TCP で要求する。
 * @param gameServerIp GameServer の IP
 * @param sessionID    発行するセッション識別子
 * @return 受け付けられた場合 true
 */

bool NotifyGameServer(const char* gameServerIp, uint64_t sessionID, uint64_t token0, uint64_t token1)
{
#ifdef _WIN32
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET)
#else
    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock < 0)
#endif
    {
        std::cerr << "[MatchmakingServer] TCP ソケット作成失敗\n";
        return false;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(INTERNAL_TCP_PORT);
    inet_pton(AF_INET, gameServerIp, &addr.sin_addr);

    if (connect(sock, (sockaddr*)&addr, sizeof(addr)) < 0)
    {
        std::cerr << "[MatchmakingServer] GameServer への TCP 接続失敗\n";
        close(sock);
        return false;
    }

    SessionStartPacket startPkt{};
    startPkt.sessionID = sessionID;
    startPkt.token0 = token0;
    startPkt.token1 = token1;    
    send(sock, (char*)&startPkt, sizeof(startPkt), 0);
    std::cout << "[MatchmakingServer] SessionStart 送信 sessionID=" << sessionID << "\n";

    SessionReadyPacket readyPkt{};
    int received = recv(sock, (char*)&readyPkt, sizeof(readyPkt), 0);

    close(sock);

    if (received != (int)sizeof(readyPkt) || readyPkt.accepted == 0)
    {
        std::cerr << "[MatchmakingServer] GameServer がセッションを拒否しました\n";
        return false;
    }

    std::cout << "[MatchmakingServer] SessionReady 受信 sessionID="
        << readyPkt.sessionID << "\n";
    return true;
}

int main()
{
#ifdef _WIN32
    // ログは UTF-8（/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる。
    // Linux（EC2）は最初から UTF-8
    SetConsoleOutputCP(CP_UTF8);
#endif
    if (enet_initialize() != 0)
    {
        std::cerr << "[MatchmakingServer] ENet の初期化に失敗しました\n";
        return 1;
    }

    std::thread broadcaster(BroadcastThread);
    broadcaster.detach();

    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = MATCHMAKING_PORT;

    ENetHost* server = enet_host_create(&address, MAX_CLIENTS, 1, 0, 0);
    if (!server)
    {
        std::cerr << "[MatchmakingServer] ENetHost の作成に失敗しました\n";
        enet_deinitialize();
        return 1;
    }

    // セッション ID の上位に、起動した時刻（秒）を入れる
    g_sessionEpoch = (uint64_t)std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count() & 0xFFFFFFFFu;

    std::cout << "[MatchmakingServer] 起動完了 ポート: " << MATCHMAKING_PORT << "\n";
    std::cout << "[MatchmakingServer] protocol v" << MIN_CLIENT_VERSION << "〜v" << PROTOCOL_VERSION
        << " を受け付ける\n";

    std::vector<ClientInfo> waitingClients;

    // --- 負荷計測 ---
    using clk = std::chrono::steady_clock;
    auto   statLast = clk::now();
    int    statLoops = 0, statMatches = 0, statFailed = 0;
    double statNotifySum = 0.0, statNotifyMax = 0.0;

    while (g_running)
    {
        ENetEvent event{};
        // タイムアウト0：今キューにあるイベントだけ捌いて必ず抜ける。
        // 10ms待ちにすると到着が続く限り抜けられず、マッチング処理が飢餓状態になる。
        while (enet_host_service(server, &event, 0) > 0)
        {
            if (event.type == ENET_EVENT_TYPE_CONNECT)
            {
                std::cout << "[MatchmakingServer] クライアント接続\n";
                waitingClients.push_back({ event.peer, false });
            }
            else if (event.type == ENET_EVENT_TYPE_RECEIVE)
            {
                const uint8_t* d = event.packet->data;
                const size_t   n = event.packet->dataLength;
                if (n >= 1 && (MatchPacketType)d[0] == MatchPacketType::JoinQueue)
                {
                    // 版番号は種類の直後。審査版のクライアントはここに 0（未使用の port）を入れている。
                    // 入口のパケットは後ろに欄を足すだけなので、知っている長さ以上なら読む
                    uint16_t ver = 0;
                    if (n >= 1 + sizeof(uint16_t)) std::memcpy(&ver, d + 1, sizeof(ver));

                    JoinQueuePacket pkt{};
                    uint8_t reject = 0xFF;   // 0xFF = 受け付ける
                    if (ver < MIN_CLIENT_VERSION || ver > PROTOCOL_VERSION || n < sizeof(JoinQueuePacket))
                        reject = REJECT_VERSION;
                    else
                    {
                        std::memcpy(&pkt, d, sizeof(pkt));
                        // 2対2と4人戦は、試合のルール（step2）とモードの選択（step3）ができてから開ける
                        if (pkt.mode != GameMode::Duel) reject = REJECT_MODE;
                    }

                    if (reject != 0xFF)
                    {
                        RejectedPacket rj{};
                        rj.reason = reject;
                        rj.minVersion = MIN_CLIENT_VERSION;
                        rj.maxVersion = PROTOCOL_VERSION;
                        enet_peer_send(event.peer, 0,
                            enet_packet_create(&rj, sizeof(rj), ENET_PACKET_FLAG_RELIABLE));
                        enet_peer_disconnect_later(event.peer, 0);
                        std::cout << "[MatchmakingServer] JoinQueue 拒否 理由=" << (int)reject
                            << " 版=" << ver << " (" << n << "B)\n";
                    }
                    else
                    {
                        for (auto& c : waitingClients)
                        {
                            if (c.peer == event.peer)
                            {
                                c.ready = true;
                                c.mode = pkt.mode;
                                std::cout << "[MatchmakingServer] JoinQueue 受信 版=" << ver << "\n";
                                break;
                            }
                        }
                    }
                }
                enet_packet_destroy(event.packet);
            }
            else if (event.type == ENET_EVENT_TYPE_DISCONNECT)
            {
                std::cout << "[MatchmakingServer] クライアント切断\n";
                waitingClients.erase(
                    std::remove_if(waitingClients.begin(), waitingClients.end(),
                        [&](const ClientInfo& c) { return c.peer == event.peer; }),
                    waitingClients.end());
            }
        }

        // 1ループで捌けるだけマッチさせる。
        // if のままだと ENet の10msタイムアウトに律速され、1周期に1組しか成立しない。
        // erase で readyList のポインタが無効化されるため、内側で毎回作り直す。
        while (true)
        {
            // 切断済み・切断中のピアを掴んだまま MatchFound を送っても届かない。
            // ENetPeer はホストの配列から再利用されるので、待機列に残った
            // ポインタが死んだ接続を指していることがある。
            // 相手側は正常に試合へ進むため、片側だけ埋まった卓ができてしまう
            waitingClients.erase(
                std::remove_if(waitingClients.begin(), waitingClients.end(),
                    [](const ClientInfo& c) {
                        return !c.peer || c.peer->state != ENET_PEER_STATE_CONNECTED;
                    }),
                waitingClients.end());

            std::vector<ClientInfo*> readyList;
            for (auto& c : waitingClients)
                if (c.ready) readyList.push_back(&c);
            if (readyList.size() < 2) break;
            ENetPeer* p0 = readyList[0]->peer;
            ENetPeer* p1 = readyList[1]->peer;

            uint64_t sid = NextSessionID();
            uint64_t tok0 = MakeToken();
            uint64_t tok1 = MakeToken();

            // GameServer への TCP 通知は同期ブロッキング。所要時間を計測する
            auto   notifyBegin = clk::now();
            bool   ok = NotifyGameServer("127.0.0.1", sid, tok0, tok1);
            double notifyMs = std::chrono::duration<double, std::milli>(clk::now() - notifyBegin).count();
            statNotifySum += notifyMs;
            if (notifyMs > statNotifyMax) statNotifyMax = notifyMs;

            if (!ok)
            {
                ++statFailed;
                std::cerr << "[MatchmakingServer] セッション通知失敗。スキップします\n";
                readyList[0]->ready = false;
                readyList[1]->ready = false;
                continue;
            }
            ++statMatches;

            ENetPeer* slotPeer[2] = { p0, p1 };
            uint64_t  slotTok[2] = { tok0, tok1 };
            for (int s = 0; s < 2; ++s)
            {
                MatchFoundPacket matchPkt{};
                matchPkt.sessionID = sid;
                matchPkt.token = slotTok[s];
                matchPkt.slot = (uint8_t)s;
                matchPkt.gameHost = 0;          // 0 = ロビーと同じ住所（ゲームサーバーは同じマシン）
                matchPkt.gamePort = GAME_PORT;
                ENetPacket* ep = enet_packet_create(
                    &matchPkt, sizeof(matchPkt), ENET_PACKET_FLAG_RELIABLE);
                enet_peer_send(slotPeer[s], 0, ep);
            }
            enet_host_flush(server);
            std::cout << "[MatchmakingServer] MatchFound 送信 sessionID=" << sid
                << " peers=" << (int)p0->incomingPeerID << "," << (int)p1->incomingPeerID
                << " state=" << (int)p0->state << "," << (int)p1->state << "\n";

            waitingClients.erase(
                std::remove_if(waitingClients.begin(), waitingClients.end(),
                    [&](const ClientInfo& c) { return c.peer == p0 || c.peer == p1; }),
                waitingClients.end());
        }
        ++statLoops;
        double sinceMs = std::chrono::duration<double, std::milli>(clk::now() - statLast).count();
        if (sinceMs >= 1000.0)
        {
            double sec = sinceMs / 1000.0;
            int ready = 0;
            for (auto& c : waitingClients) if (c.ready) ++ready;
            int done = statMatches + statFailed;

            printf("[MMSTAT] queue=%zu ready=%d matches/s=%.1f failed/s=%.1f "
                "notify(avg/max)=%.2f/%.2fms loopHz=%.1f\n",
                waitingClients.size(), ready,
                statMatches / sec, statFailed / sec,
                done ? statNotifySum / done : 0.0, statNotifyMax,
                statLoops / sec);
            fflush(stdout);

            statLast = clk::now();
            statLoops = 0; statMatches = 0; statFailed = 0;
            statNotifySum = 0.0; statNotifyMax = 0.0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    enet_host_destroy(server);
    enet_deinitialize();
    return 0;
}