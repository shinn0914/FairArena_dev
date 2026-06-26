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
}

SceneType TitleScene::GetNextScene() const
{
    return SceneType::Matchmaking;
}
