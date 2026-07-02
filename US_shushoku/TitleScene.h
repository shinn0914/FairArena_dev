#pragma once
#include "Scene.h"
#include"SceneType.h"
#include"Graphics.h"

class TitleScene : public Scene
{
private:
    bool finished = false;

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

