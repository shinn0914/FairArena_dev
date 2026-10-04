#include "ResultScene.h"
#include"Input.h"
#include"Debug.h"

ResultScene::ResultScene(Graphics& graphics, ResultType result)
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
    else if (resultType == ResultType::Draw)
    {
        Debug::Log("DRAW");
    }
    else if (resultType == ResultType::Cancelled)
    {
        Debug::Log("MATCH CANCELLED");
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
    if (resultType == ResultType::Clear)
    {
        g.DrawTextUI("CLEAR", 50, 20);
    }
    else if (resultType == ResultType::Gameover)
    {
        g.DrawTextUI("GAME OVER", 50, 20);
    }
    else if (resultType == ResultType::Disconnect)
    {
        g.DrawTextUI("OPPONENT DISCONNECTED", 50, 20);
    }
    else if (resultType == ResultType::Draw)
    {
        g.DrawTextUI("DRAW", 50, 20);
    }
    else if (resultType == ResultType::Cancelled)
    {
        g.DrawTextUI("MATCH CANCELLED", 50, 20);
    }
    g.DrawTextUI("PRESS ENTER TO TITLE", 50, 60);
}

SceneType ResultScene::GetNextScene() const
{
    return SceneType::Title;
}


