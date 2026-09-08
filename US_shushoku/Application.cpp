/**
 * @file Application.cpp
 * @brief アプリケーションの初期化・メインループ処理。
 */
#include "Application.h"
#include "Input.h"
#include "SceneManager.h"
#include "Debug.h"
#include"DeterminismTest.h"
#include"GameSettings.h"
#include <string>

 /// @brief 接続先サーバーのドメイン名。Route 53 の A レコードに対応する。
static const std::string SERVER_ADDRESS = "35.75.139.198";

bool Application::Initialize(HINSTANCE hInstance)
{
    enet_initialize();

    GameSettings::Get().Load();   // 感度・音量を前回の値に戻す

    // 足音の抽選用。決定論シムは NetRand を使うので srand の影響を受けない
    srand((unsigned)time(nullptr));

    if (!window.Create(hInstance))
        return false;

    if (!graphics.Initialize(window.GetHWND()))
        return false;

    sceneManager.InitializeAudio();

    // コマンドライン引数でサーバー IP を上書き可能（ローカルテスト用）
    std::string serverIp = SERVER_ADDRESS;
    if (__argc >= 2)
        serverIp = __argv[1];

    Debug::Log("接続先サーバー: " + serverIp);

    sceneManager.ChangeScene(SceneType::Title, graphics, network, serverIp);

    // 決定性セルフチェック: サーバー起動ログのハッシュと一致すること
    char detBuf[16];
    sprintf_s(detBuf, "%08X", RunDeterminismTest());
    Debug::Log(std::string("[DetTest] hash=") + detBuf);

    return true;
}

int Application::Run()
{
    MSG msg = {};

    while (true)
    {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
                return (int)msg.wParam;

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
    sceneManager.Update(timer.DeltaTime(), graphics);
}

void Application::Render()
{
    graphics.BeginFrame();
    sceneManager.Draw(graphics);
    graphics.EndFrame();
}