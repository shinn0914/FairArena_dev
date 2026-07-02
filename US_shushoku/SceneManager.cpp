/**
 * @file SceneManager.cpp
 * @brief SceneManager ÇÃé¿ëïÅBPhase3 à»ç~ LobbyScene Çîpé~ÅB
 */
#include "SceneManager.h"
#include "Scene.h"
#include "TitleScene.h"
#include "GameScene.h"
#include "ResultScene.h"
#include "NetworkManager.h"
#include "PacketType.h"
#include "Debug.h"
#include "MatchmakingScene.h"

SceneManager::SceneManager() = default;
SceneManager::~SceneManager() = default;

void SceneManager::SetScene(std::unique_ptr<Scene> scene)
{
    currentScene = std::move(scene);
}

void SceneManager::Update(float dt, Graphics& g)
{
    if (!currentScene) return;

    currentScene->Update(dt, g);

    if (currentScene->IsFinished())
    {
        // Game Å® Result ëJà⁄éûÇ…ÉäÉUÉãÉgéÌï ÇéÊìæÇµÇƒêÿífÇ∑ÇÈ
        if (currentScene->GetNextScene() == SceneType::Result)
        {
            auto gameScene = dynamic_cast<GameScene*>(currentScene.get());
            if (gameScene)
            {
                resultType = gameScene->GetResultType();
                network->Disconnect();
            }
        }

        ChangeScene(currentScene->GetNextScene(), g);
    }
}

void SceneManager::Draw(Graphics& g)
{
    if (currentScene)
        currentScene->Draw(g);
}

void SceneManager::ChangeScene(SceneType type, Graphics& g)
{
    switch (type)
    {
    case SceneType::Title:
        currentScene = std::make_unique<TitleScene>(g);
        break;

    case SceneType::Matchmaking:
        currentScene = std::make_unique<MatchmakingScene>(g, *network, serverIp);
        break;

    case SceneType::Game:
        currentScene = std::make_unique<GameScene>(g, *network);
        break;

    case SceneType::Result:
        currentScene = std::make_unique<ResultScene>(g, resultType);
        break;
    }
}

void SceneManager::ChangeScene(SceneType type, Graphics& g, NetworkManager& net, const std::string& ip)
{
    network = &net;
    serverIp = ip;
    ChangeScene(type, g);
}

Scene* SceneManager::GetCurrentScene()
{
    return currentScene.get();
}
