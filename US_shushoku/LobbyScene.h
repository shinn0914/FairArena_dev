#pragma once
#include "Scene.h"
#include"NetworkManager.h"
#include<string>

class Graphics;

class LobbyScene : public Scene
{
public:
	LobbyScene(Graphics& graphics, NetworkManager& net, NetworkRole role);

	void Update(float dt, Graphics& g) override;
	void Draw(Graphics& g) override;
	bool IsFinished() const override;
	SceneType GetNextScene() const override;

private:
	NetworkManager& network;
	NetworkRole role;

	bool finished = false;
	std::string statusText = "ê⁄ë±ë“ã@íÜ...";
};

