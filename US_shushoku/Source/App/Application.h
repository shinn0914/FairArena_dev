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

