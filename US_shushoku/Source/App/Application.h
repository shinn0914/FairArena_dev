#pragma once
#include "App/Window.h"
#include "Render/Graphics.h"
#include "App/Timer.h"
#include"World/World.h"
#include"Render/DebugRenderer.h"
#include"Scene/SceneManager.h"
#include"Network/NetworkManager.h"

class Application
{
public:
    /// @brief 同じプロフィールのクライアントがもう動いているか（B2c）。ログインの保存と session.txt を取り合わないように、
    ///        2つ目は起動させない。Application を作る前（WinMain）に呼ぶ
    static bool AlreadyRunning();
    bool Initialize(HINSTANCE hInstance);
    ~Application();
    int Run();

private:
   
    void Update();
    void Render();

private:
    Window window;
    Graphics graphics;
    Timer timer;
    SceneManager sceneManager;
    NetworkManager network;
};

