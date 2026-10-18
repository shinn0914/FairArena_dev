#pragma once
#include "Scene/Scene.h"
#include "Scene/SceneType.h"
#include "Render/Graphics.h"
#include "UI/UiParts.h"

/**
 * @class TitleScene
 * @brief タイトル、操作の説明、案内の文。決定のキーのどれかでマッチングを始める。
 */
class TitleScene : public Scene
{
private:
    bool finished = false;
    UiParts::PressGate gate;   ///< 結果の画面から押したままのキーで、試合を始めないようにする
    float time = 0.0f;         ///< 案内の文の点滅に使う

public:
    TitleScene(Graphics& graphics);

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;

    SceneType GetNextScene() const override;

    bool IsFinished() const override
    {
        return finished;
    }
};