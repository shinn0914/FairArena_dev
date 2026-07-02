// GameServer.cpp : このファイルには 'main' 関数が含まれています。プログラム実行の開始と終了がそこで行われます。
//

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <enet/enet.h>
#include <iostream>
#include <vector>
#include <thread>
#include <chrono>

#include"GameSession.h"

/// @brief ゲームサーバーのリスンポート
static constexpr uint16_t GAME_SERVER_PORT = 7777;

/// @brief 同時接続できるクライアントの最大数
static constexpr size_t MAX_CLIENTS = 100;


int main()
{
    if (enet_initialize() != 0)
    {
        std::cerr << "[GameServer] ENet の初期化に失敗しました\n";
        return 1;
    }

    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = GAME_SERVER_PORT;

    ENetHost* server = enet_host_create(&address, MAX_CLIENTS, 1, 0, 0);
    if (!server)
    {
        std::cerr << "[GameServer] ENetHost の作成に失敗しました\n";
        enet_deinitialize();
        return 1;
    }

    std::cout << "[GameServer] 起動完了 ポート: " << GAME_SERVER_PORT << "\n";

    // 待機中のクライアントキュー
    std::vector<ENetPeer*> waitingClients;

    // アクティブなセッション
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

                // 2人揃ったらセッション開始
                if (waitingClients.size() >= 2)
                {
                    ENetPeer* p0 = waitingClients[0];
                    ENetPeer* p1 = waitingClients[1];
                    waitingClients.erase(
                        waitingClients.begin(),
                        waitingClients.begin() + 2);

                    GameSession* session = new GameSession(p0, p1);
                    session->Start();
                    sessions.push_back(session);

                    std::cout << "[GameServer] セッション開始\n";
                }
            }
            else if (event.type == ENET_EVENT_TYPE_RECEIVE)
            {
                // セッションにパケットを転送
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

                // 待機中から削除
                waitingClients.erase(
                    std::remove(waitingClients.begin(), waitingClients.end(), event.peer),
                    waitingClients.end());

                // セッションに通知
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

        // 各セッションを更新
        for (auto* session : sessions)
        {
            session->Update(server);
        }

        // 終了したセッションを削除
        sessions.erase(
            std::remove_if(sessions.begin(), sessions.end(),
                [](GameSession* s) {
                    if (s->IsFinished()) { delete s; return true; }
                    return false;
                }),
            sessions.end());

        // 60tick = 16ms 待機
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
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
