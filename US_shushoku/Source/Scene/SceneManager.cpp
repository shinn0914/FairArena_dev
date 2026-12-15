/**
 * @file SceneManager.cpp
 * @brief SceneManager の実装。Phase3 以降 LobbyScene を廃止。
 */
#include "Scene/SceneManager.h"
#include "Scene/Scene.h"
#include "Scene/TitleScene.h"
#include "Scene/TitleStage.h"
#include "Scene/TitleSounds.h"
#include "Scene/GameScene.h"
#include "Scene/ResultScene.h"
#include "Network/NetworkManager.h"
#include "Net/Packets.h"
#include "App/Debug.h"
#include "Scene/MatchmakingScene.h"
#include "Scene/DiagScene.h"
#include "Scene/AccountScene.h"
#include "Scene/RecordsScene.h"
#include "Scene/ReplayScene.h"
#include "Scene/RangeScene.h"
#include "Network/PlayerAccount.h"
#include"App/GameSettings.h"

SceneManager::SceneManager() = default;
SceneManager::~SceneManager() = default;

void SceneManager::InitializeAudio()
{
    // 音源はアプリ起動時に一度だけ読む（シーンを跨いで鳴らせるようにする）
    audio.Initialize();
    audio.Load("gunshot", L"assets/Sound/gunshot.wav", true);   // 3D（モノラル）
    audio.Load("footstep_01", L"assets/Sound/footstep_01.wav", true);
    audio.Load("footstep_02", L"assets/Sound/footstep_02.wav", true);
    audio.Load("footstep_03", L"assets/Sound/footstep_03.wav", true);
    audio.Load("footstep_04", L"assets/Sound/footstep_04.wav", true);
    audio.Load("footstep_05", L"assets/Sound/footstep_05.wav", true);
    audio.Load("hit", L"assets/Sound/hit.wav");
    audio.Load("hurt", L"assets/Sound/hurt.wav");
    audio.Load("kill", L"assets/Sound/kill.wav");
    audio.Load("reload", L"assets/Sound/reload.wav");
    audio.Load("empty", L"assets/Sound/empty.wav");
    audio.Load("round_start", L"assets/Sound/round_start.wav");
    audio.Load("win", L"assets/Sound/win.wav");
    audio.Load("lose", L"assets/Sound/lose.wav");
    audio.Load("impact", L"assets/Sound/impact.wav", true);   // 3D（モノラル）
    TitleSounds::Load(audio);   // タイトルの演出の効果音（プログラムで作る）と曲
    audio.SetMasterVolume(GameSettings::Get().masterVolume);
}

void SceneManager::SetScene(std::unique_ptr<Scene> scene)
{
    currentScene = std::move(scene);
}

void SceneManager::Update(float dt, Graphics& g)
{
    if (!currentScene) return;

    audio.Update(dt);   // シーンに関係なくエンジンを回す
    PlayerAccount::Get().Update();   // ログインの返事を処理する（どの画面でも。B2b）
    
    currentScene->Update(dt, g);

    if (currentScene->IsFinished())
    {
        // Title → Matchmaking：選んだモードを覚えて、マッチングと次のタイトルへ渡す
        if (auto title = dynamic_cast<TitleScene*>(currentScene.get()))
            selectedMode = title->GetSelectedMode();

        // マッチングから接続診断へ行くのは、サーバーにつながらなかったとき（自動で調べる）
        diagAutomatic = (dynamic_cast<MatchmakingScene*>(currentScene.get()) != nullptr);

        // Game → Result：結果と得点を受け取ってから、接続を切る
        if (currentScene->GetNextScene() == SceneType::Result)
        {
            auto gameScene = dynamic_cast<GameScene*>(currentScene.get());
            if (gameScene)
            {
                summary = gameScene->GetMatchSummary();
                network->Disconnect();
            }
        }
        ChangeScene(currentScene->GetNextScene(), g);
    }
}

void SceneManager::Draw(Graphics& g)
{
    if (currentScene)
        currentScene->Draw(g);
}

void SceneManager::ChangeScene(SceneType type, Graphics& g)
{
    switch (type)
    {
    case SceneType::Title:
    {
        // 起動して初めのタイトルだけ、イントロを流す（試合から戻ったときは、すぐメニュー）
        const bool first = !titleStage;
        if (first) titleStage = std::make_unique<TitleStage>(g, audio);
        else titleStage->Restart();   // 戻ってきたときは、次のラウンドから流す
        currentScene = std::make_unique<TitleScene>(g, selectedMode, audio, *titleStage, first);
        break;
    }
    case SceneType::Matchmaking:
        currentScene = std::make_unique<MatchmakingScene>(g, *network, audio, serverIp, selectedMode);
        break;
    case SceneType::Game:
        audio.StopMusic(TitleSounds::MUSIC_FADE_OUT);   // タイトルの曲は、試合に入ったら下げて止める
        currentScene = std::make_unique<GameScene>(g, *network, audio, serverIp, resumeNextGame, selectedMode);
        resumeNextGame = false;
        break;
    case SceneType::Result:
        currentScene = std::make_unique<ResultScene>(g, summary);
        break;
    case SceneType::Diagnostics:
        currentScene = std::make_unique<DiagScene>(g, serverIp, diagAutomatic);
        break;
    case SceneType::Account:
        currentScene = std::make_unique<AccountScene>(g);
        break;
    case SceneType::Records:
        // 再生の画面から戻ったときは、置いておいた戦績の画面（一覧と選んでいた試合）に戻す
        if (parkedRecords)
        {
            currentScene = std::move(parkedRecords);
            if (auto records = dynamic_cast<RecordsScene*>(currentScene.get())) records->Resume();
        }
        else currentScene = std::make_unique<RecordsScene>(g);
        break;
    case SceneType::Replay:
        if (auto records = dynamic_cast<RecordsScene*>(currentScene.get()))
        {
            auto replay = std::make_unique<ReplayScene>(g, audio, records->TakeReplay(), records->ReplayDetail());
            parkedRecords = std::move(currentScene);
            currentScene = std::move(replay);
        }
        break;
    case SceneType::Range:
        audio.StopMusic(TitleSounds::MUSIC_FADE_OUT);   // タイトルの曲は、射撃場に入ったら下げて止める
        currentScene = std::make_unique<RangeScene>(g, audio);
        break;
    }
}

void SceneManager::ChangeScene(SceneType type, Graphics& g, NetworkManager& net, const std::string& ip)
{
    network = &net;
    serverIp = ip;
    ChangeScene(type, g);
}

bool SceneManager::OpenReplayFile(const std::string& path, Graphics& g, NetworkManager& net, const std::string& ip)
{
    network = &net;   // Esc でタイトルへ行くときに使う
    serverIp = ip;
    ReplayData::Match m;
    if (!ReplayData::LoadFile(path, m)) return false;
    currentScene = std::make_unique<ReplayScene>(g, audio, std::move(m), MatchRecords::Detail{}, true);
    return true;
}

Scene* SceneManager::GetCurrentScene()
{
    return currentScene.get();
}
