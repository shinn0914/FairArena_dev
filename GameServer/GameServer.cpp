/**
  * @file GameServer.cpp
  * @brief ゲームサーバーのエントリーポイント。Linux 対応版。
  */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#define close(s)    closesocket(s)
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
#include <algorithm>
#include <chrono>
#include <cstring>
#include<cstdio>
#include "GameSession.h"
#include "DeterminismTest.h"

  /// @brief クライアント向け ENet リスンポート
static constexpr uint16_t GAME_PORT = 7777;

/// @brief MatchmakingServer との内部 TCP 通信ポート
static constexpr uint16_t INTERNAL_TCP_PORT = 7780;

/// @brief 同時接続できるクライアントの最大数
static constexpr size_t MAX_CLIENTS = 400;

#pragma pack(push, 1)

/**
 * @struct SessionStartPacket
 * @brief MatchmakingServer から受信するセッション開始要求。
 */
struct SessionStartPacket
{
    uint32_t sessionID;
};

/**
 * @struct SessionReadyPacket
 * @brief MatchmakingServer への返答パケット。
 */
struct SessionReadyPacket
{
    uint32_t sessionID;
    uint8_t  accepted;
};

#pragma pack(pop)

/// @brief MatchmakingServer から通知された予約済みスロット数
static std::atomic<int> g_pendingSlots{ 0 };

/**
 * @brief MatchmakingServer からの TCP 接続を受け付けるスレッド関数。
 */
void TcpListenerThread()
{
#ifdef _WIN32
    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCKET)
#else
    int listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock < 0)
#endif
    {
        std::cerr << "[GameServer] TCP ソケット作成失敗\n";
        return;
    }

    int opt = 1;
    setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, (char*)&opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(INTERNAL_TCP_PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(listenSock, (sockaddr*)&addr, sizeof(addr)) < 0)
    {
        std::cerr << "[GameServer] TCP bind 失敗\n";
        close(listenSock);
        return;
    }

    listen(listenSock, 10);
    std::cout << "[GameServer] TCP リスナー起動 ポート: " << INTERNAL_TCP_PORT << "\n";

    while (true)
    {
#ifdef _WIN32
        SOCKET clientSock = accept(listenSock, nullptr, nullptr);
        if (clientSock == INVALID_SOCKET) continue;
#else
        int clientSock = accept(listenSock, nullptr, nullptr);
        if (clientSock < 0) continue;
#endif

        SessionStartPacket startPkt{};
        int received = recv(clientSock, (char*)&startPkt, sizeof(startPkt), 0);
        if (received != (int)sizeof(startPkt))
        {
            close(clientSock);
            continue;
        }

        std::cout << "[GameServer] SessionStart 受信 sessionID="
            << startPkt.sessionID << "\n";

        g_pendingSlots.fetch_add(1);

        SessionReadyPacket readyPkt{};
        readyPkt.sessionID = startPkt.sessionID;
        readyPkt.accepted = 1;
        send(clientSock, (char*)&readyPkt, sizeof(readyPkt), 0);

        std::cout << "[GameServer] SessionReady 送信 sessionID="
            << startPkt.sessionID << "\n";

        close(clientSock);
    }

    close(listenSock);
}

int main()
{
    if (enet_initialize() != 0)
    {
        std::cerr << "[GameServer] ENet の初期化に失敗しました\n";
        return 1;
    }

    // Determinism self-check: must match the client's [DetTest] hash
    printf("[DetTest] hash=%08X\n", RunDeterminismTest());

    std::thread tcpThread(TcpListenerThread);
    tcpThread.detach();

    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = GAME_PORT;

    ENetHost* server = enet_host_create(&address, MAX_CLIENTS, 1, 0, 0);
    if (!server)
    {
        std::cerr << "[GameServer] ENetHost の作成に失敗しました\n";
        enet_deinitialize();
        return 1;
    }

    std::cout << "[GameServer] 起動完了 ポート: " << GAME_PORT << "\n";

    std::vector<ENetPeer*>    waitingClients;
    std::vector<GameSession*> sessions;

    // --- 負荷計測 ---
    using clk = std::chrono::steady_clock;
    auto     statLast = clk::now();
    int      statLoops = 0;
    double   statWorkSum = 0.0, statWorkMax = 0.0;
    uint32_t lastSentPk = server->totalSentPackets;
    uint32_t lastRecvPk = server->totalReceivedPackets;
    uint32_t lastSentB = server->totalSentData;
    uint32_t lastRecvB = server->totalReceivedData;

    while (true)
    {
        auto loopBegin = clk::now();
        ENetEvent event{};
        while (enet_host_service(server, &event, 0) > 0)
        {
            if (event.type == ENET_EVENT_TYPE_CONNECT)
            {
                std::cout << "[GameServer] クライアント接続\n";
                // 数秒の瞬断で切断扱いにしない。ENet は再送で信頼パケットを保持する
                enet_peer_timeout(event.peer, 32, 8000, 20000);
                waitingClients.push_back(event.peer);

                if (waitingClients.size() >= 2 && g_pendingSlots > 0)
                {
                    g_pendingSlots.fetch_sub(1);

                    ENetPeer* p0 = waitingClients[0];
                    ENetPeer* p1 = waitingClients[1];
                    waitingClients.erase(
                        waitingClients.begin(),
                        waitingClients.begin() + 2);

                    GameSession* session = new GameSession(p0, p1);
                    session->Start();
                    sessions.push_back(session);

                    std::cout << "[GameServer] セッション開始 残りスロット: "
                        << g_pendingSlots << "\n";
                }
            }
            else if (event.type == ENET_EVENT_TYPE_RECEIVE)
            {
                for (auto* session : sessions)
                {
                    if (session->HasPeer(event.peer))
                    {
                        session->OnReceive(event.peer, event.packet);
                        break;
                    }
                }
                enet_packet_destroy(event.packet);
            }
            else if (event.type == ENET_EVENT_TYPE_DISCONNECT)
            {
                std::cout << "[GameServer] クライアント切断\n";

                waitingClients.erase(
                    std::remove(waitingClients.begin(), waitingClients.end(), event.peer),
                    waitingClients.end());

                for (auto* session : sessions)
                {
                    if (session->HasPeer(event.peer))
                    {
                        session->OnDisconnect(event.peer);
                        break;
                    }
                }
            }
        }

        for (auto* session : sessions)
            session->Update(server);

        sessions.erase(
            std::remove_if(sessions.begin(), sessions.end(),
                [](GameSession* s) {
                    if (s->IsFinished()) { delete s; return true; }
                    return false;
                }),
            sessions.end());

        // このループでの実処理時間（スリープを除く）
        double workMs = std::chrono::duration<double, std::milli>(clk::now() - loopBegin).count();
        statWorkSum += workMs;
        if (workMs > statWorkMax) statWorkMax = workMs;
        ++statLoops;

        // 1秒ごとに集計を出力
        double sinceMs = std::chrono::duration<double, std::milli>(clk::now() - statLast).count();
        if (sinceMs >= 1000.0)
        {
            double sec = sinceMs / 1000.0;

            uint32_t sentPk = server->totalSentPackets - lastSentPk;
            uint32_t recvPk = server->totalReceivedPackets - lastRecvPk;
            uint32_t sentB = server->totalSentData - lastSentB;
            uint32_t recvB = server->totalReceivedData - lastRecvB;

            printf("[STAT] sessions=%zu loopHz=%.1f work(avg/max)=%.2f/%.2fms "
                "in=%.0fpkt/s(%.1fKB/s) out=%.0fpkt/s(%.1fKB/s)\n",
                sessions.size(),
                statLoops / sec,
                statLoops ? statWorkSum / statLoops : 0.0, statWorkMax,
                recvPk / sec, recvB / sec / 1024.0,
                sentPk / sec, sentB / sec / 1024.0);
            fflush(stdout);   // nohup 経由でも即ログに出す

            statLast = clk::now();
            statLoops = 0; statWorkSum = 0.0; statWorkMax = 0.0;
            lastSentPk = server->totalSentPackets;
            lastRecvPk = server->totalReceivedPackets;
            lastSentB = server->totalSentData;
            lastRecvB = server->totalReceivedData;
        }


        // 60Hz の予算から実処理時間を差し引いた分だけ眠る。
        // 固定16msだと実周期 = 16ms + 処理時間 になり、
        // 負荷が増えるほど GameState の配信レートが 60Hz を割る。
        constexpr double TICK_BUDGET_MS = 1000.0 / 60.0;
        double sleepMs = TICK_BUDGET_MS - workMs;
        if (sleepMs > 0.0)
            std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(sleepMs));
    }

    enet_host_destroy(server);
    enet_deinitialize();
    return 0;
}