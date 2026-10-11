#include "Scene/TitleScene.h"
#include "App/Input.h"
#include"UI/UiText.h"
#include <cmath>

TitleScene::TitleScene(Graphics& graphics)
{
}

void TitleScene::Update(float dt, Graphics& g)
{
    time += dt;
    // クリック・Enter・Space のどれでも開始。前の画面から押しっぱなしのキーでは始めない
    if (gate.Update(dt, UiParts::ConfirmHeld()))
        finished = true;
}

void TitleScene::Draw(Graphics& g)
{
    using namespace UiParts;
    g.BeginHUD();

    CenterText(g, UiText::GAME_TITLE, 110.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 2.6f);
    ControlsPanel(g, 250.0f);
    // 来場者に「いつ終わるか」を伝える。サーバーの MAX_ROUNDS を変えたらここも直す
    CenterText(g, UiText::TITLE_RULE, 548.0f, Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.75f);

    // 開始の案内はゆっくり点滅させ、置いてあるだけの画面でも目を引くようにする。
    // 乗算済みアルファなので色にも a を掛ける（a だけ下げても暗くならない）
    float a = 0.55f + 0.45f * sinf(time * 3.0f);
    CenterText(g, UiText::TITLE_START, 610.0f,
        Rgba(1.0f * a, 0.85f * a, 0.4f * a, a), 0.9f);

    g.EndHUD();
}

SceneType TitleScene::GetNextScene() const
{
    return SceneType::Matchmaking;
}
