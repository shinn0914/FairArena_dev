#include "Application.h"
#include"Input.h"
#include"SceneManager.h"
#include<string>

bool Application::Initialize(HINSTANCE hInstance)
{
    if (!window.Create(hInstance))
    {
        return false;
    }

    if (!graphics.Initialize(window.GetHWND()))
    {
        return false;
    }
    // コマンドライン引数で判定
    // 例: game.exe host  または  game.exe 192.168.1.5
    std::string arg;
    int argc = __argc;
    if (argc >= 2)
        arg = __argv[1];

    if (arg == "host")
    {
        network.StartHost();
        sceneManager.ChangeScene(SceneType::Lobby, graphics, network, NetworkRole::Host);
    }
    else if (!arg.empty())
    {
        // 引数がIPアドレスとして解釈
        network.ConnectToHost(arg.c_str());
        sceneManager.ChangeScene(SceneType::Lobby, graphics, network, NetworkRole::Client);
    }
    else
    {
        // 引数なし → タイトル画面（後でLobby選択UIに発展）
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