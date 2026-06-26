/**
 * @file MatchmakingScene.cpp
 * @brief MatchmakingScene の実装。
 */

#include "MatchmakingScene.h"
#include "Graphics.h"
#include "Input.h"
#include "Debug.h"

MatchmakingScene::MatchmakingScene(Graphics& graphics, NetworkManager& net, const std::string& serverIp)
	:network(net)
	,serverIp(serverIp)
	,state(MatchmakingState::Idle)
	,role(NetworkRole::None)
{
    // マッチ成立時のコールバックを登録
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
        // スペースキーでマッチング開始
        if (Input::KeyDown(VK_SPACE))
        {
            StartMatching();
        }
        break;

    case MatchmakingState::Searching:
        // 毎フレーム受信パケットを処理
        matchClient.Update();

        if (pendingDisconnect)
        {
            pendingDisconnect = false;

            if (foundPacket.isHost)
            {
                network.StartHost(LISTEN_PORT);
                role = NetworkRole::Host;
                Debug::Log("[MatchmakingScene] ホスト役で起動");
            }
            else
            {
                opponentIp = foundPacket.opponentIp;
                opponentPort = foundPacket.opponentPort;
                role = NetworkRole::Client;
                Debug::Log("[MatchmakingScene] クライアント役 接続先: " + opponentIp);
            }

            matchClient.Disconnect();
            network.DestroyMatchmakingHost();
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
        g.DrawTextUI("MATCHING...", 50, 20);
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
	return SceneType::Lobby;
}

NetworkRole MatchmakingScene::GetNetworkRole() const
{
    return role;
}

std::string MatchmakingScene::GetOpponentIp() const
{
    return opponentIp;
}

uint16_t MatchmakingScene::GetOpponentPort() const
{
    return opponentPort;
}

void MatchmakingScene::StartMatching()
{
    ENetHost* sharedHost = network.CreateMatchmakingHost();
    if (!sharedHost)
    {
        Debug::Log("[MatchmakingScene] ENetHost の作成に失敗しました");
        return;
    }

    if (!matchClient.Connect(sharedHost, serverIp))
    {
        Debug::Log("[MatchmakingScene] サーバーへの接続に失敗しました");
        network.DestroyMatchmakingHost();
        return;
    }

    matchClient.JoinQueue(LISTEN_PORT);
    state = MatchmakingState::Searching;
    Debug::Log("[MatchmakingScene] マッチング開始");
}
