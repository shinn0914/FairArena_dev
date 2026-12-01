#include<enet/enet.h>
#include "App/Application.h"


int WINAPI WinMain(
    HINSTANCE hInstance,
    HINSTANCE,
    LPSTR,
    int)
{
    // 同じプロフィールのクライアントがもう動いていれば、知らせて起動しない（B2c）。
    // Application を作る前に見る（作ってから止めると、作っていない画面の片付けで止まる）
    if (Application::AlreadyRunning())
    {
        MessageBoxW(nullptr, L"FAIR ARENA はすでに起動しています。", L"FAIR ARENA", MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    Application app;

    if (!app.Initialize(hInstance))
    {
        return -1;
    }

    return app.Run();
}