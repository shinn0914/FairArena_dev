#include "TitleScene.h"
#include"Input.h"

TitleScene::TitleScene(Graphics& graphics)
{
}

void TitleScene::Update(float dt, Graphics& g)
{
    if (Input::KeyDown(VK_RETURN))
    {
        finished = true;
    }




}

void TitleScene::Draw(Graphics& g)
{
    g.DrawTextUI("1v1 FPS", 50, 20);
    g.DrawTextUI("PRESS ENTER TO START", 50, 50);
}

SceneType TitleScene::GetNextScene() const
{
    return SceneType::Matchmaking;
}
