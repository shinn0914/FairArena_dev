/**
 * @file MatchmakingScene.cpp
 * @brief MatchmakingScene の実装。
 *        マッチ成立後に GameServer へ接続して GameScene へ遷移する。
 */
#include "MatchmakingScene.h"
#include "Graphics.h"
#include "Input.h"
#include "Debug.h"
#include"SessionStore.h"

MatchmakingScene::MatchmakingScene(
    Graphics& graphics,
    NetworkManager& net,
    const std::string& serverIp)
    : network(net)
    , serverIp(serverIp)
    , state(MatchmakingState::Idle)
{
    matchClient.onMatchFound = [this](const MatchFoundPacket& pkt)
        {
            foundPacket = pkt;
            pendingDisconnect = true;
        };
}

void MatchmakingScene::Update(float dt, Graphics& g)
{
    switch (state)
    {
    case MatchmakingState::Idle:
        if (Input::KeyDown(VK_SPACE))
            StartMatching();
        break;

    case MatchmakingState::Searching:
        // ESC: stop searching and go back to the start screen. Without this a
        // missing opponent left MATCHING... on screen with no way out.
        if (Input::KeyDown(VK_ESCAPE))
        {
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();
            pendingDisconnect = false;
            state = MatchmakingState::Idle;
            Debug::Log("[MatchmakingScene] matching cancelled");
            break;
        }
        matchClient.Update();

        if (pendingDisconnect)
        {
            pendingDisconnect = false;

            // マッチング用ホストを解放してから GameServer に接続する
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();

            // GameServer で本人確認に使う鍵を先に渡しておく
            network.SetSessionKey(foundPacket.sessionID, foundPacket.token);

            // クラッシュしても次回起動で戻れるよう鍵を残す
            SessionStore::Save(foundPacket.sessionID, foundPacket.token, serverIp);

            if (!network.ConnectToGameServer(serverIp.c_str(), GAME_PORT))
            {
                Debug::Log("[MatchmakingScene] GameServer への接続に失敗しました");
                state = MatchmakingState::Idle;
                return;
            }

            Debug::Log("[MatchmakingScene] GameServer に接続中: " + serverIp);
            state = MatchmakingState::Found;
            finished = true;
        }
        break;

    case MatchmakingState::Found:
        break;
    }
}

void MatchmakingScene::Draw(Graphics& g)
{
    switch (state)
    {
    case MatchmakingState::Idle:
        g.DrawTextUI("PRESS SPACE TO START MATCHING", 50, 20);
        break;
    case MatchmakingState::Searching:
        g.DrawTextUI("MATCHING...   ESC: CANCEL", 50, 20);
        break;
    case MatchmakingState::Found:
        g.DrawTextUI("MATCH FOUND!", 50, 20);
        break;
    }
}

bool MatchmakingScene::IsFinished() const
{
    return finished;
}

SceneType MatchmakingScene::GetNextScene() const
{
    return SceneType::Game;
}

void MatchmakingScene::StartMatching()
{
    ENetHost* sharedHost = network.CreateMatchmakingHost();
    if (!sharedHost)
    {
        Debug::Log("[MatchmakingScene] ENetHost の作成に失敗しました");
        return;
    }

    if (!matchClient.Connect(sharedHost, serverIp, MATCH_PORT))
    {
        Debug::Log("[MatchmakingScene] マッチメイキングサーバーへの接続に失敗しました");
        network.DestroyMatchmakingHost();
        return;
    }

    // listenPort は Phase3 では使用しないため 0 を送る
    matchClient.JoinQueue(0);
    state = MatchmakingState::Searching;
    Debug::Log("[MatchmakingScene] マッチング開始");
}
