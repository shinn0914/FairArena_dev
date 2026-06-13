#include "LobbyScene.h"
#include"Graphics.h"
#include"Input.h"

LobbyScene::LobbyScene(Graphics& graphics, NetworkManager& net, NetworkRole role)
	:network(net),role(role)
{
	//接続完了コールバック
	network.onPeerConnected = [this]()
		{
			statusText = "接続完了！ゲーム開始...";

			//ホストがゲーム開始を通知
			if (this->role == NetworkRole::Host)
			{
				this->network.SendGameStart();
				finished = true;
			}
		};
	//ホストからゲーム開始通知を受けたクライアント側
	network.onGameStart = [this]()
		{
			finished = true;
		};
}

void LobbyScene::Update(float dt, Graphics& g)
{
	network.Update();
}

void LobbyScene::Draw(Graphics& g)
{
	if (role == NetworkRole::Host)
		g.DrawTextUI("HOST - 相手の接続を待っています", 50, 50);
	else
		g.DrawTextUI("CLIENT - ホストに接続中", 50, 50);

	g.DrawTextUI(statusText, 50, 80);
}

bool LobbyScene::IsFinished() const
{
	return finished;
}

SceneType LobbyScene::GetNextScene() const
{
	return SceneType::Game;
}
