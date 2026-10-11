#pragma once
#include "Window.h"
#include "Graphics.h"
#include "Timer.h"
#include"World.h"
#include"DebugRenderer.h"
#include"SceneManager.h"
#include"NetworkManager.h"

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

