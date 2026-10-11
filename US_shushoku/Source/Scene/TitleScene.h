#pragma once
#include "Scene/Scene.h"
#include "Scene/SceneType.h"
#include "Render/Graphics.h"
#include "UI/UiParts.h"

/**
 * @class TitleScene
 * @brief Title, controls and a prompt. Any confirm key starts matching.
 */
class TitleScene : public Scene
{
private:
    bool finished = false;
    UiParts::PressGate gate;   ///< a key still held from the result screen must not start a match
    float time = 0.0f;         ///< drives the blinking prompt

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