#pragma once
#include "Scene.h"
#include"SceneType.h"
#include"World.h"
#include"Camera.h"
#include"Weapon.h"
#include"ResultScene.h"


class Graphics;

class GameScene : public Scene
{
private:
    World world;
    Camera camera;
    Weapon weapon;

    bool finished = false;

    ResultType resulttype = ResultType::Clear;

public:
    GameScene(Graphics& graphics);

    void Update(float dt, Graphics& g) override;

    void Draw(Graphics& g) override;

    bool IsFinished() const override;

    SceneType GetNextScene() const override;

    ResultType GetResultType() const;

};

