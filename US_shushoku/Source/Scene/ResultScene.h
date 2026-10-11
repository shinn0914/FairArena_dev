#pragma once
#include "Scene/Scene.h"
#include "Render/Graphics.h"
#include "UI/UiParts.h"

/**
 * @class ResultScene
 * @brief Shows how the match ended, then goes back to the title on its own so
 *        an unattended exhibition machine never sits on a stale result.
 */
class ResultScene : public Scene
{
private:
    /// @brief Seconds before the title comes back without anyone pressing a key.
    static constexpr float AUTO_RETURN = 15.0f;

    bool finished = false;
    MatchSummary summary;
    UiParts::PressGate gate;     ///< the click that ended the match must not skip this screen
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