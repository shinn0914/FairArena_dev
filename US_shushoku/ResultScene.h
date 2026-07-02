#pragma once
#include "Scene.h"
#include"Graphics.h"



class ResultScene : public Scene
{
private:
    bool finished = false;

    ResultType resultType;

public:
    ResultScene(Graphics& graphics,ResultType result);

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;

    bool IsFinished() const override
    {
        return finished;
    }

    SceneType GetNextScene() const override;
};

