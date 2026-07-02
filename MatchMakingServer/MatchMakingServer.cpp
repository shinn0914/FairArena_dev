// MatchMakingServer.cpp : このファイルには 'main' 関数が含まれています。プログラム実行の開始と終了がそこで行われます。
/**
 * @file MatchMakingServer.cpp
 * @brief マッチメイキングサーバーのエントリーポイント。
 *        2クライアントをペアにし、GameServer にセッション開始を TCP で通知してから
 *        両クライアントに MatchFound を送信する。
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
#include "MatchPackets.h"
#include "MatchPacketType.h"

 /// @brief クライアント向け ENet リスンポート
static constexpr uint16_t MATCHMAKING_PORT = 7778;

/// @brief 同時接続できるクライアントの最大数
static constexpr size_t MAX_CLIENTS = 100;

/// @brief LAN ブロードキャスト送信ポート
static constexpr uint16_t BROADCAST_PORT = 7779;

/// @brief ブロードキャスト識別文字列
static constexpr const char* BROADCAST_MSG = "MATCH_SERVER";

/// @brief GameServer の内部 TCP 通信ポート
static constexpr uint16_t INTERNAL_TCP_PORT = 7780;

/// @brief GameServer の ENet ポート（クライアントが接続する）
static constexpr uint16_t GAME_PORT = 7777;

static std::atomic<bool>     g_running = true;
static std::atomic<uint32_t> g_sessionID = 1; ///< セッション識別子（インクリメント）

/**
 * @struct ClientInfo
 * @brief 接続してきたクライアントの情報。
 */
struct ClientInfo
{
    ENetPeer* peer;    ///< ENet ピア
    bool      ready;   ///< JoinQueue 受信済みフラグ
};

// ========================================
// LAN ブロードキャストスレッド
// ========================================

/**
 * @brief 1 秒ごとに LAN ブロードキャストを送信するスレッド関数。
 */
void BroadcastThread()
{
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

    BOOL broadcast = TRUE;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST,
        (char*)&broadcast, sizeof(broadcast));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(BROADCAST_PORT);
    addr.sin_addr.s_addr = INADDR_BROADCAST;

    while (g_running)
    {
        sendto(sock, BROADCAST_MSG, (int)strlen(BROADCAST_MSG), 0,
            (sockaddr*)&addr, sizeof(addr));
        Sleep(1000);
    }

    closesocket(sock);
}

// ========================================
// GameServer との TCP 内部通信
// ========================================

/**
 * @brief GameServer にセッション開始を TCP で要求する。
 * @param gameServerIp GameServer の IP（localhost 想定）
 * @param sessionID    発行するセッション識別子
 * @return GameServer が受け付けた場合 true
 */
bool NotifyGameServer(const char* gameServerIp, uint32_t sessionID)
{
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET)
    {
        std::cerr << "[MatchmakingServer] TCP ソケット作成失敗\n";
        return false;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(INTERNAL_TCP_PORT);
    inet_pton(AF_INET, gameServerIp, &addr.sin_addr);

    if (connect(sock, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR)
    {
        std::cerr << "[MatchmakingServer] GameServer への TCP 接続失敗\n";
        closesocket(sock);
        return false;
    }

    // SessionStart 送信
    SessionStartPacket startPkt{};
    startPkt.sessionID = sessionID;
    send(sock, (char*)&startPkt, sizeof(startPkt), 0);
    std::cout << "[MatchmakingServer] SessionStart 送信 sessionID=" << sessionID << "\n";

    // SessionReady 受信
    SessionReadyPacket readyPkt{};
    int received = recv(sock, (char*)&readyPkt, sizeof(readyPkt), 0);

    closesocket(sock);

    if (received != sizeof(readyPkt) || readyPkt.accepted == 0)
    {
        std::cerr << "[MatchmakingServer] GameServer がセッションを拒否しました\n";
        return false;
    }

    std::cout << "[MatchmakingServer] SessionReady 受信 sessionID=" << readyPkt.sessionID << "\n";
    return true;
}

// ========================================
// main
// ========================================

int main()
{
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

    std::cout << "[MatchmakingServer] 起動完了 ポート: " << MATCHMAKING_PORT << "\n";

    // 待機中クライアントのキュー（複数ペアに対応）
    std::vector<ClientInfo> waitingClients;

    while (g_running)
    {
        ENetEvent event{};
        while (enet_host_service(server, &event, 10) > 0)
        {
            if (event.type == ENET_EVENT_TYPE_CONNECT)
            {
                std::cout << "[MatchmakingServer] クライアント接続\n";
                waitingClients.push_back({ event.peer, false });
            }
            else if (event.type == ENET_EVENT_TYPE_RECEIVE)
            {
                if (event.packet->dataLength >= sizeof(JoinQueuePacket))
                {
                    JoinQueuePacket pkt{};
                    std::memcpy(&pkt, event.packet->data, sizeof(pkt));
                    if (pkt.type == MatchPacketType::JoinQueue)
                    {
                        for (auto& c : waitingClients)
                        {
                            if (c.peer == event.peer)
                            {
                                c.ready = true;
                                std::cout << "[MatchmakingServer] JoinQueue 受信\n";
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

        // ready 状態のクライアントが2人揃ったらペアを作る
        std::vector<ClientInfo*> readyList;
        for (auto& c : waitingClients)
            if (c.ready) readyList.push_back(&c);

        if (readyList.size() >= 2)
        {
            ENetPeer* p0 = readyList[0]->peer;
            ENetPeer* p1 = readyList[1]->peer;

            uint32_t sid = g_sessionID.fetch_add(1);

            // GameServer にセッション開始を通知
            if (!NotifyGameServer("127.0.0.1", sid))
            {
                std::cerr << "[MatchmakingServer] セッション通知失敗。スキップします\n";
                // ready フラグをリセットして次のサイクルで再試行
                readyList[0]->ready = false;
                readyList[1]->ready = false;
                continue;
            }

            // 両クライアントに MatchFound を送信
            MatchFoundPacket matchPkt{};
            for (ENetPeer* peer : { p0, p1 })
            {
                ENetPacket* ep = enet_packet_create(
                    &matchPkt, sizeof(matchPkt), ENET_PACKET_FLAG_RELIABLE);
                enet_peer_send(peer, 0, ep);
            }
            enet_host_flush(server);
            std::cout << "[MatchmakingServer] MatchFound 送信 sessionID=" << sid << "\n";

            // キューから2人を削除
            waitingClients.erase(
                std::remove_if(waitingClients.begin(), waitingClients.end(),
                    [&](const ClientInfo& c) { return c.peer == p0 || c.peer == p1; }),
                waitingClients.end());

            // 切断を待つ（非ブロッキング。次のサイクルで処理される）
        }
    }

    enet_host_destroy(server);
    enet_deinitialize();
    return 0;
}

// プログラムの実行: Ctrl + F5 または [デバッグ] > [デバッグなしで開始] メニュー
// プログラムのデバッグ: F5 または [デバッグ] > [デバッグの開始] メニュー

// 作業を開始するためのヒント: 
//    1. ソリューション エクスプローラー ウィンドウを使用してファイルを追加/管理します 
//   2. チーム エクスプローラー ウィンドウを使用してソース管理に接続します
//   3. 出力ウィンドウを使用して、ビルド出力とその他のメッセージを表示します
//   4. エラー一覧ウィンドウを使用してエラーを表示します
//   5. [プロジェクト] > [新しい項目の追加] と移動して新しいコード ファイルを作成するか、[プロジェクト] > [既存の項目の追加] と移動して既存のコード ファイルをプロジェクトに追加します
//   6. 後ほどこのプロジェクトを再び開く場合、[ファイル] > [開く] > [プロジェクト] と移動して .sln ファイルを選択します
