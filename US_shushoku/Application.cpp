/**
 * @file Application.cpp
 * @brief アプリケーションの初期化・メインループ実装。
 */
#include "Application.h"
#include"Input.h"
#include"SceneManager.h"
#include"Debug.h"
#include"ServerDiscovery.h"
#include<string>

bool Application::Initialize(HINSTANCE hInstance)
{
    enet_initialize();

    if (!window.Create(hInstance))
        return false;

    if (!graphics.Initialize(window.GetHWND()))
        return false;
    //サーバーIPを自動探索（引数で上書き可能）
    std::string serverIp = ServerDiscovery::Discover(5);
    if (__argc >= 2)
        serverIp = __argv[1];
    Debug::Log("マッチメイキングサーバー: " + serverIp);

    sceneManager.ChangeScene(SceneType::Title, graphics, network, serverIp);

    return true;
}

int Application::Run()
{
    MSG msg = {};


    while (true)
    {
        while (PeekMessage(
            &msg,
            nullptr,
            0,
            0,
            PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                return (int)msg.wParam;
            }

            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }

        timer.Update();
        Update();
        Render();
       
    }

}

Application::~Application()
{
    enet_deinitialize();
}

void Application::Update()
{
    Input::Update();
    sceneManager.Update(timer.DeltaTime(),graphics);

   
}

void Application::Render()
{
    graphics.BeginFrame();

    sceneManager.Draw(graphics);

    graphics.EndFrame();
}