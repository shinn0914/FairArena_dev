/**
 * @file GameServer.cpp
 * @brief ゲームサーバーのエントリーポイント。
 *        TCP ポート 7780 で MatchmakingServer からのセッション要求を受け付け、
 *        ENet ポート 7777 でクライアントとの通信を行う。
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <enet/enet.h>
#include <iostream>
#include <vector>
#include <thread>
#include <atomic>
#include <algorithm>
#include "GameSession.h"

 /// @brief クライアント向け ENet リスンポート
static constexpr uint16_t GAME_PORT = 7777;

/// @brief MatchmakingServer との内部 TCP 通信ポート
static constexpr uint16_t INTERNAL_TCP_PORT = 7780;

/// @brief 同時接続できるクライアントの最大数
static constexpr size_t MAX_CLIENTS = 100;

// ========================================
// サーバー間 TCP パケット定義
// ========================================
#pragma pack(push, 1)

/**
 * @struct SessionStartPacket
 * @brief MatchmakingServer から受信するセッション開始要求。
 */
struct SessionStartPacket
{
    uint32_t sessionID; ///< セッション識別子
};

/**
 * @struct SessionReadyPacket
 * @brief MatchmakingServer への返答パケット。
 */
struct SessionReadyPacket
{
    uint32_t sessionID; ///< 対応するセッション識別子
    uint8_t  accepted;  ///< 1: 受付OK, 0: 拒否
};

#pragma pack(pop)

/// @brief MatchmakingServer から通知された予約済みスロット数
static std::atomic<int> g_pendingSlots{ 0 };

// ========================================
// TCP リスナースレッド
// ========================================

/**
 * @brief MatchmakingServer からの TCP 接続を受け付けるスレッド関数。
 *        SessionStart を受信したら SessionReady を返し g_pendingSlots をインクリメントする。
 */
void TcpListenerThread()
{
    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCKET)
    {
        std::cerr << "[GameServer] TCP ソケット作成失敗\n";
        return;
    }

    // アドレス再利用設定
    int opt = 1;
    setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, (char*)&opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(INTERNAL_TCP_PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(listenSock, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR)
    {
        std::cerr << "[GameServer] TCP bind 失敗\n";
        closesocket(listenSock);
        return;
    }

    listen(listenSock, 10);
    std::cout << "[GameServer] TCP リスナー起動 ポート: " << INTERNAL_TCP_PORT << "\n";

    while (true)
    {
        SOCKET clientSock = accept(listenSock, nullptr, nullptr);
        if (clientSock == INVALID_SOCKET) continue;

        // SessionStart 受信
        SessionStartPacket startPkt{};
        int received = recv(clientSock, (char*)&startPkt, sizeof(startPkt), 0);
        if (received != sizeof(startPkt))
        {
            closesocket(clientSock);
            continue;
        }

        std::cout << "[GameServer] SessionStart 受信 sessionID=" << startPkt.sessionID << "\n";

        // セッションスロットを予約
        g_pendingSlots.fetch_add(1);

        // SessionReady を返送
        SessionReadyPacket readyPkt{};
        readyPkt.sessionID = startPkt.sessionID;
        readyPkt.accepted = 1;
        send(clientSock, (char*)&readyPkt, sizeof(readyPkt), 0);

        std::cout << "[GameServer] SessionReady 送信 sessionID=" << startPkt.sessionID << "\n";

        closesocket(clientSock);
    }

    closesocket(listenSock);
}

// ========================================
// main
// ========================================

int main()
{
    if (enet_initialize() != 0)
    {
        std::cerr << "[GameServer] ENet の初期化に失敗しました\n";
        return 1;
    }

    // TCP リスナーをバックグラウンドで起動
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

    while (true)
    {
        ENetEvent event{};
        while (enet_host_service(server, &event, 0) > 0)
        {
            if (event.type == ENET_EVENT_TYPE_CONNECT)
            {
                std::cout << "[GameServer] クライアント接続\n";
                waitingClients.push_back(event.peer);

                // 予約済みスロットがあり2人揃ったらセッション開始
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

        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    enet_host_destroy(server);
    enet_deinitialize();
    return 0;
}