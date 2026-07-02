// MatchMakingServer.cpp : このファイルには 'main' 関数が含まれています。プログラム実行の開始と終了がそこで行われます。
/**
 * @file MatchmakingServer.cpp
 * @brief マッチメイキングサーバーのエントリーポイント。
 *        2クライアントを受け付けてP2P接続情報を通知し終了する。
 */

#ifdef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif 
#include<WinSock2.h>
#include<enet/enet.h>
#include <iostream>
#include<vector>
#include<thread>
#include<atomic>
#include<WS2tcpip.h>
#include"MatchPackets.h"
#include"MatchPacketType.h"

/**@brief マッチメイキングサーバーのリスンポート*/
static constexpr uint16_t MATCHMAKING_PORT = 7778;

/** @brief 受け付けるクライアントの最大数 */
static constexpr size_t MAX_CLIENTS = 2;

static constexpr uint16_t BROADCAST_PORT = 7779;
static constexpr const char* BROADCAST_MSG = "MATCH_SERVER";

static std::atomic<bool> g_running = true;


/**
 * @brief 接続してきたクライアントの情報
 */
struct ClientInfo
{
    ENetPeer* peer;       ///< ENet ピア
    char      ip[64];     ///< クライアントのIPアドレス
    uint16_t  listenPort; ///< クライアントがホスト役になるときのポート
};

// ブロードキャスト送信スレッド関数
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

int main()
{
    if (enet_initialize() != 0)
    {
        std::cerr<< "[Server] ENet の初期化に失敗しました\n";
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
        std::cerr << "[Server] ENetHost の作成に失敗しました\n";
        enet_deinitialize();
        return 1;
    }
    while (true)
    {
        std::cout << "[Server] 起動完了 ポート: " << MATCHMAKING_PORT << "\n";
        std::cout << "[Server] クライアントを待機中...\n";

        std::vector<ClientInfo> clients;

        //2クライアントが揃うまでイベントループ
        while (clients.size() < MAX_CLIENTS
            || clients[0].listenPort == 0
            || clients[1].listenPort == 0)
        {
            ENetEvent event{};
            while (enet_host_service(server, &event, 100) > 0)
            {
                if (event.type == ENET_EVENT_TYPE_CONNECT)
                {
                    char ip[64]{};

                    enet_address_get_host_ip(&event.peer->address, ip, sizeof(ip));
                    std::cout << "[Server] 接続: " << ip << "\n";
                    ClientInfo info{};
                    info.peer = event.peer;
                    strncpy_s(info.ip, sizeof(info.ip), ip, _TRUNCATE);
                    info.listenPort = 0;
                    clients.push_back(info);
                }
                else if (event.type == ENET_EVENT_TYPE_RECEIVE)
                {
                    // JoinQueuePacket を受信してリスンポートを記録
                    if (event.packet->dataLength >= sizeof(JoinQueuePacket))
                    {
                        JoinQueuePacket pkt{};
                        std::memcpy(&pkt, event.packet->data, sizeof(pkt));

                        if (pkt.type == MatchPacketType::JoinQueue)
                        {
                            for (auto& c : clients)
                            {
                                if (c.peer == event.peer)
                                {
                                    c.listenPort = pkt.port;
                                    std::cout << "[Server] JoinQueue 受信 ポート: " << pkt.port << "\n";
                                    break;
                                }
                            }
                        }
                    }
                    enet_packet_destroy(event.packet);
                }
                else if (event.type == ENET_EVENT_TYPE_DISCONNECT)
                {
                    std::cout << "[Server] 切断されました\n";
                }
            }
        }

        std::cout << "[Server] 2クライアント接続完了。マッチング処理を開始...\n";

        // clients[0] をホスト役に決定して双方に通知
        for (int i = 0; i < 2; i++)
        {
            MatchFoundPacket pkt{};
            pkt.type = MatchPacketType::MatchFound;

            int opponent = 1 - i;
            strncpy_s(pkt.opponentIp, sizeof(pkt.opponentIp),
                clients[opponent].ip, _TRUNCATE);
            pkt.opponentPort = clients[opponent].listenPort;
            pkt.isHost = (i == 0);

            ENetPacket* enetPkt = enet_packet_create(
                &pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);

            enet_peer_send(clients[i].peer, 0, enetPkt);

            std::cout << "[Server] MatchFound 送信 -> "
                << clients[i].ip
                << " isHost=" << pkt.isHost << "\n";
        }

        enet_host_flush(server);

        // 両クライアントが自分から切断するまで待つ
        int disconnected = 0;
        while (disconnected < 2)
        {
            ENetEvent event{};
            if (enet_host_service(server, &event, 100) > 0)
            {
                if (event.type == ENET_EVENT_TYPE_DISCONNECT)
                {
                    disconnected++;
                    std::cout << "[Server] クライアント切断確認 " << disconnected << "/2\n";
                }
            }
        }

        std::cout << "[Server] マッチング完了。サーバーを終了します\n";
    }
    g_running = false;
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
