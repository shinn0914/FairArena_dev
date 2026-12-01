/**
 * @file Application.cpp
 * @brief アプリケーションの初期化・メインループ処理。
 */
#include "App/Application.h"
#include "App/Input.h"
#include "Scene/SceneManager.h"
#include "App/Debug.h"
#include"Sim/DeterminismTest.h"
#include"App/GameSettings.h"
#include"Network/SessionStore.h"
#include"Network/RelayRoute.h"
#include"Network/PlayerAccount.h"
#include"App/DevTools.h"
#include <string>

 /// @brief 接続先サーバーのドメイン名。Route 53 の A レコードに対応する。
static const std::string SERVER_ADDRESS = "35.75.139.198";

bool Application::AlreadyRunning()
{
    // 印（名前つきミューテックス）は閉じずに持ち続け、プロセスが終わると OS が消す
    std::wstring name = L"Local\\FairArenaClient";
#if DEV_TOOLS
    for (int i = 1; i < __argc; ++i)
    {
        const std::string a = __argv[i];
        if (a.rfind("--profile=", 0) == 0) name += L"_" + std::wstring(a.begin() + 10, a.end());
    }
#endif
    static HANDLE mutex = nullptr;
    mutex = CreateMutexW(nullptr, FALSE, name.c_str());
    return mutex != nullptr && GetLastError() == ERROR_ALREADY_EXISTS;
}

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
    std::string profile;
    std::string quick;   // 開発用：タイトルを飛ばすモード（duel / team / ffa）。空なら飛ばさない
    bool forceRelay = false;   // 443番の中継を必ず使う（N2b。UDP が通る回線で中継を試すとき）
    std::string proxy;         // 中継の WebSocket をこのプロキシ（host:port）だけに通す。空なら Windows の設定
#if DEV_TOOLS
    // デバッグ専用: 同じPCで2つ起動して対戦テストするとき、
    // session.txt の奪い合いを避けるために保存先を分ける。
    // 製品では1台1インスタンスなので不要。
    for (int i = 1; i < __argc; ++i)
    {
        std::string a = __argv[i];
        if (a.rfind("--profile=", 0) == 0) { profile = a.substr(10); continue; }
        // 回線の数字を1秒ごとに CSV に書く（中継と UDP の比べっこ用。H）
        if (a.rfind("--netlog=", 0) == 0) { network.SetNetLog(a.substr(9)); continue; }
        // タイトルを飛ばして、そのモードのマッチングへ。タイトルでまだ選べないモードを試すため
        if (a.rfind("--quick=", 0) == 0) { quick = a.substr(8); continue; }
        // マウスを掴まない。試験のクライアントを、ほかの作業の横で動かすとき
        if (a == "--no-capture") { Input::DisableCapture(); continue; }
        if (a == "--force-relay") { forceRelay = true; continue; }
        if (a.rfind("--proxy=", 0) == 0) { proxy = a.substr(8); continue; }
        // 試験用：直接の UDP が届かない回線のまね（lobby・game・all）。自動で中継へ切り替わるのを確かめる（N2b）
        if (a.rfind("--block-udp=", 0) == 0) { RelayRoute::SetTestBlockUdp(a.substr(12)); continue; }
        serverIp = a;
    }
#else
    for (int i = 1; i < __argc; ++i)
    {
        std::string a = __argv[i];
        // 製品でも使う：回線を変えて測るときは Release で動かす（H）
        if (a.rfind("--netlog=", 0) == 0) { network.SetNetLog(a.substr(9)); continue; }
        // 製品でも使う：中継と UDP の比べっこ、プロキシの回線の試験（N2b）
        if (a == "--force-relay") { forceRelay = true; continue; }
        if (a.rfind("--proxy=", 0) == 0) { proxy = a.substr(8); continue; }
        serverIp = a;
}
#endif

    Debug::Log("接続先サーバー: " + serverIp);
    RelayRoute::Configure(forceRelay, proxy);
    // 設定画面の「通信の経路」（N2b）。自動なら UDP から試す
    RelayRoute::SetAlwaysRelay(GameSettings::Get().netRoute == GameSettings::ROUTE_ALWAYS_RELAY);

    SessionStore::SetProfile(profile);
    // プレイヤーのアカウント（B2b）。API はロビーと同じ住所（EC2 は 443番の HTTPS、手元は 127.0.0.1:8080）。
    // 保存したログインがあれば、まだ使えるかを裏で確かめ始める
    PlayerAccount::Get().Start(serverIp, profile);

    uint64_t    resumeSid = 0;
    uint8_t     resumeTok[SESSION_TOKEN_BYTES] = {};
    std::string resumeHost;
    uint16_t    resumePort = 0;
    GameMode    resumeMode = GameMode::Duel;
    if (SessionStore::Load(resumeSid, resumeTok, resumeHost, resumePort, resumeMode, 60))
    {
        // 進行中の試合が残っている。タイトルを飛ばして、戻るか抜けるかを聞く画面へ（版7）。
        // 繋ぎ直す先は記録したゲームサーバー。serverIp（ロビー）は変えない
        Debug::Log("[Application] 進行中の試合を検出。戻るかを聞きます");
        network.SetSessionKey(resumeSid, resumeTok, resumeHost, resumePort);
        sceneManager.SetSelectedMode(resumeMode);   // 聞く画面にモードを出す
        sceneManager.SetResumeNextGame(true);
        sceneManager.ChangeScene(SceneType::Game, graphics, network, serverIp);
    }
    else if (!quick.empty())
    {
        sceneManager.SetSelectedMode(quick == "team" ? GameMode::Team
            : quick == "ffa" ? GameMode::FreeForAll : GameMode::Duel);
        sceneManager.ChangeScene(SceneType::Matchmaking, graphics, network, serverIp);
    }
    else
    {
        sceneManager.ChangeScene(SceneType::Title, graphics, network, serverIp);
    }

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
    PlayerAccount::Get().Stop();
    RelayRoute::Shutdown();
    enet_deinitialize();
}

void Application::Update()
{
    window.SyncDisplayMode();   // 設定画面や Alt+Enter で変わった表示の形を反映する（描画の大きさは BeginFrame で合わせる）
    Input::Update();
    sceneManager.Update(timer.DeltaTime(), graphics);
    Input::ClearText();   // 入力欄に渡すキーは、そのフレームの画面だけが読む（B2b）
}

void Application::Render()
{
    graphics.BeginFrame();
    sceneManager.Draw(graphics);
    graphics.EndFrame();
}