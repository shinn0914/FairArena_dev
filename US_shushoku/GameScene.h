#pragma once
#include "Scene.h"
#include"SceneType.h"
#include"World.h"
#include"Camera.h"
#include"Weapon.h"
#include"ResultScene.h"
#include"NetworkManager.h"


class Graphics;

class GameScene : public Scene
{
private:
    void SetNetworkCallbacks();

    World world;
    Camera camera;
    Weapon weapon;
    NetworkManager& network;

    bool finished = false;

    ResultType resulttype = ResultType::Clear;

    float winTimer = -1.0f;

public:
    GameScene(Graphics& graphics, NetworkManager& net);

    void Update(float dt, Graphics& g) override;

    void Draw(Graphics& g) override;

    bool IsFinished() const override;

    SceneType GetNextScene() const override;

    ResultType GetResultType() const;

};

