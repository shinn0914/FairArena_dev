#pragma once
#include "Scene.h"
#include"NetworkManager.h"
#include<string>

class Graphics;

class LobbyScene : public Scene
{
public:
	// ホスト役用（既存）
	LobbyScene(Graphics& graphics, NetworkManager& net, NetworkRole role);

	// クライアント役用（新規）
	LobbyScene(Graphics& graphics, NetworkManager& net,
		const std::string& hostIp, uint16_t hostPort);

	void Update(float dt, Graphics& g) override;
	void Draw(Graphics& g) override;
	bool IsFinished() const override;
	SceneType GetNextScene() const override;

private:
	NetworkManager& network;
	NetworkRole role;

	bool finished = false;
	std::string statusText = "接続待機中...";
};

