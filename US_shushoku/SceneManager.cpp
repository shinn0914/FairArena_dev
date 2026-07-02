#include "SceneManager.h"
#include"Scene.h"
#include"TitleScene.h"
#include"GameScene.h"
#include"ResultScene.h"
#include"NetworkManager.h"
#include"PacketType.h"
#include"Debug.h"
#include "LobbyScene.h"
#include "MatchmakingScene.h"

SceneManager::SceneManager() = default;

SceneManager::~SceneManager() = default;

void SceneManager::SetScene(std::unique_ptr<Scene> scene)
{
	currentScene = std::move(scene);
}

void SceneManager::Update(float dt, Graphics& g)
{
    if (!currentScene)
    {
        return;
    }

    currentScene->Update(dt, g);

    if (currentScene->IsFinished())
    {
        if (currentScene->GetNextScene() == SceneType::Result)
        {
            auto gameScene = dynamic_cast<GameScene*>(currentScene.get());
            if (gameScene)
            {
                resultType = gameScene->GetResultType();
                network->Disconnect();
            }
        }
        //MatchmakingScene->LobbyScene‚Ì‘JˆÚŽž‚Éƒ[ƒ‹‚ðŽæ“¾
        if (currentScene->GetNextScene() == SceneType::Lobby)
        {
            auto matchScene = dynamic_cast<MatchmakingScene*>(currentScene.get());
            if (matchScene)
            {
                if (matchScene->GetNetworkRole() == NetworkRole::Host)
                {
                    ChangeScene(SceneType::Lobby, g, *network, NetworkRole::Host);
                }
                else
                {
                    currentScene = std::make_unique<LobbyScene>(
                        g, *network,
                        matchScene->GetOpponentIp(),
                        matchScene->GetOpponentPort());
                }
                return;
            }
        }
        ChangeScene(currentScene->GetNextScene(),g);
    }
}

void SceneManager::Draw(Graphics& g)
{
    if (currentScene)
    {
        currentScene->Draw(g);
    }
}

void SceneManager::ChangeScene(SceneType type, Graphics& g)
{
    switch (type)
    {
    case SceneType::Title:

        currentScene =
            std::make_unique<TitleScene>(g);

        break;

    case SceneType::Game:

        currentScene = std::make_unique<GameScene>(g, *network);

        break;

    case SceneType::Result:

        currentScene =
            std::make_unique<ResultScene>(g,resultType);

        break;
    case SceneType::Matchmaking:
        currentScene = 
            std::make_unique<MatchmakingScene>(g, *network, serverIp);
        break;
    }
}

void SceneManager::ChangeScene(SceneType type, Graphics& g, NetworkManager& net, const std::string& ip)
{
    network = &net;
    serverIp = ip;
    ChangeScene(type, g);

}

void SceneManager::ChangeScene(SceneType type, Graphics& g, NetworkManager& net, NetworkRole role)
{
    network = &net;  
    switch (type)
    {
    case SceneType::Lobby:
        currentScene = std::make_unique<LobbyScene>(g, net, role);
        break;
    case SceneType::Matchmaking:
        currentScene = std::make_unique<MatchmakingScene>(g, *network, serverIp);
        break;
    default:
        ChangeScene(type, g);
        break;
   
    }
}

Scene* SceneManager::GetCurrentScene()
{
	return currentScene.get();
}
