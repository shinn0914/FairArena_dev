#pragma once
#include "Scene/Scene.h"
#include "Render/Graphics.h"
#include "UI/UiParts.h"

/**
 * @class ResultScene
 * @brief 試合の結果を見せ、その後は自分でタイトルへ戻る。
 *        無人の展示機が古い結果を出したままにならないようにするため。
 */
class ResultScene : public Scene
{
private:
    /// @brief 誰もキーを押さなくても、タイトルへ戻るまでの秒数。
    static constexpr float AUTO_RETURN = 15.0f;

    bool finished = false;
    MatchSummary summary;
    UiParts::PressGate gate;     ///< 試合を終えたクリックで、この画面を飛ばさないようにする
    float remain = AUTO_RETURN;

public:
    ResultScene(Graphics& graphics, const MatchSummary& result);

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;

    bool IsFinished() const override
    {
        return finished;
    }

    SceneType GetNextScene() const override;
};