#include "Application.h"
#include"Input.h"
#include"SceneManager.h"
#include<string>

bool Application::Initialize(HINSTANCE hInstance)
{
    if (!window.Create(hInstance))
        return false;

    if (!graphics.Initialize(window.GetHWND()))
        return false;

    std::string arg;
    if (__argc >= 2)
        arg = __argv[1];

    Debug::Log("arg: " + arg);

    if (arg == "host")
    {
        bool ok = network.StartHost();
        Debug::Log("StartHost: " + std::string(ok ? "OK" : "FAILED"));
        sceneManager.ChangeScene(SceneType::Lobby, graphics, network, NetworkRole::Host);
    }
    else if (!arg.empty())
    {
        bool ok = network.ConnectToHost(arg.c_str());
        Debug::Log("ConnectToHost: " + std::string(ok ? "OK" : "FAILED"));
        sceneManager.ChangeScene(SceneType::Lobby, graphics, network, NetworkRole::Client);
    }
    else
    {
        sceneManager.ChangeScene(SceneType::Title, graphics);
    }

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