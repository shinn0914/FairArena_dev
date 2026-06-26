/**
 * @file Application.cpp
 * @brief アプリケーションの初期化・メインループ実装。
 */
#include "Application.h"
#include"Input.h"
#include"SceneManager.h"
#include"Debug.h"
#include<string>

bool Application::Initialize(HINSTANCE hInstance)
{
    enet_initialize();

    if (!window.Create(hInstance))
        return false;

    if (!graphics.Initialize(window.GetHWND()))
        return false;

    std::string arg;
    if (__argc >= 2)
        arg = __argv[1];
    // 第1引数: マッチメイキングサーバーのIP（省略時は 127.0.0.1）
    std::string serverIp = "127.0.0.1";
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