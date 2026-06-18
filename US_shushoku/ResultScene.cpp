#include "ResultScene.h"
#include"Input.h"
#include"Debug.h"

ResultScene::ResultScene(Graphics& graphics,ResultType result)
{
    resultType = result;
    if (resultType == ResultType::Clear)
    {
        Debug::Log("CLEAR");
    }
    else if (resultType == ResultType::Gameover)
    {
        Debug::Log("GAME OVER");
    }
    else if (resultType == ResultType::Disconnect)
    {
        Debug::Log("OPPONENT DISCONNECTED");
    }
}

void ResultScene::Update(float dt, Graphics& g)
{
    if (Input::KeyDown(VK_RETURN))
    {
        finished = true;
    }
}

void ResultScene::Draw(Graphics& g)
{
}

SceneType ResultScene::GetNextScene() const
{
    return SceneType::Title;
}


