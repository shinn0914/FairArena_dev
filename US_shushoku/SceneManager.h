#pragma once
#include<memory>
#include"SceneType.h"
#include"NetworkManager.h"

class Scene;
class Graphics;
class NetworkManager;

class SceneManager
{
private:
	std::unique_ptr<Scene> currentScene;

	ResultType resultType = ResultType::Clear;
	NetworkManager* network = nullptr;

public:

	SceneManager();
	~SceneManager();   

	void SetScene(std::unique_ptr<Scene> scene);

	void Update(float dt, Graphics& g);

	void Draw(Graphics& g);

	void ChangeScene(SceneType type,Graphics& g);
	void ChangeScene(SceneType type, Graphics& g,
		NetworkManager& net, NetworkRole role);

	Scene* GetCurrentScene();
};

