/**
 * @file MatchmakingScene.cpp
 * @brief MatchmakingScene：相手を探し、ゲームサーバーに繋ぐか、タイトルへ戻る。
 */
#include "Scene/MatchmakingScene.h"
#include "Render/Graphics.h"
#include "App/Input.h"
#include "App/Debug.h"
#include "Network/SessionStore.h"
#include "UI/UiParts.h"
#include"UI/UiText.h"
#include <string>

MatchmakingScene::MatchmakingScene(
    Graphics& graphics,
    NetworkManager& net,
    const std::string& serverIp)
    : network(net)
    , serverIp(serverIp)
    , state(MatchmakingState::Idle)
{
    matchClient.onMatchFound = [this](const MatchFoundPacket& pkt)
        {
            foundPacket = pkt;
            pendingDisconnect = true;
        };
    // 版やモードが合わずに断られた。理由はログに出ている。
    // 画面は「サーバーに接続できませんでした」で済ませる（専用の文言は足さない）
    matchClient.onRejected = [this](uint8_t)
        {
            pendingReject = true;
        };
}

void MatchmakingScene::Update(float dt, Graphics& g)
{
    switch (state)
    {
    case MatchmakingState::Idle:
        // すぐに探し始める。タイトルでもうキーを押してもらっているので、
        // ここでもう一度求めると、来場者を待たせるだけだった。
        StartMatching();
        break;

    case MatchmakingState::Searching:
        elapsed += dt;
        // ESC：探すのをやめてタイトルへ戻る。これが無いと、相手がいないときに
        // 探している画面のまま抜け出せなかった。
        if (Input::KeyDown(VK_ESCAPE))
        {
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();
            pendingDisconnect = false;
            toTitle = true;
            finished = true;
            Debug::Log("[MatchmakingScene] matching cancelled");
            break;
        }
        // 誰も来なかった。デモのボットがいつも並んでいるので、これはサーバーが
        // 落ちているということ。いつまでも探さずに、そう知らせる。
        if (elapsed >= SEARCH_TIMEOUT)
        {
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();
            pendingDisconnect = false;
            failNoOpponent = true;   // サーバーには繋がっていた。相手がいなかった
            state = MatchmakingState::Failed;
            Debug::Log("[MatchmakingScene] matching timed out");
            break;
        }
        matchClient.Update();

        if (pendingReject)
        {
            // ロビーに断られた。ENet の受信処理の中ではホストを壊せないので、ここで畳む
            pendingReject = false;
            pendingDisconnect = false;
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();
            failNoOpponent = false;   // 「サーバーに接続できませんでした」を出す
            state = MatchmakingState::Failed;
            Debug::Log("[MatchmakingScene] rejected by the lobby");
            break;
        }

        // ロビーとの接続が切れた（ロビーの再起動など）。10秒の間は繋ぎ直して、並び直す。
        // 断られたときは上で畳んでいるので、ここに来るのは理由を告げられない切断だけ。
        // 待ち時間（elapsed）は戻さない。ロビーが落ち続けても30秒で諦められるように
        if (!pendingDisconnect && !matchClient.IsConnected())
        {
            if (!lobbyLost)
            {
                lobbyLost = true;
                lobbyLostElapsed = 0.0f;
                Debug::Log("[MatchmakingScene] lost the lobby, reconnecting");
            }
            lobbyLostElapsed += dt;
            if (lobbyLostElapsed >= LOBBY_RETRY_WINDOW)
            {
                matchClient.Disconnect();
                network.DestroyMatchmakingHost();
                failNoOpponent = false;   // 「サーバーに接続できませんでした」を出す
                state = MatchmakingState::Failed;
                Debug::Log("[MatchmakingScene] could not reach the lobby again");
                break;
            }
            // 前の試みが届かずに終わっていれば、次を出す
            if (!matchClient.IsConnecting()) matchClient.Reconnect();
            break;
        }
        if (lobbyLost)
        {
            lobbyLost = false;
            matchClient.JoinQueue(GameMode::Duel);
            Debug::Log("[MatchmakingScene] back in the queue after "
                + std::to_string((int)(lobbyLostElapsed * 1000.0f)) + "ms");
        }

        if (pendingDisconnect)
        {
            pendingDisconnect = false;

            // ゲームサーバーに繋ぐ前に、マッチング用のホストを手放す
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();

            // 繋ぐゲームサーバー。住所が 0 ならロビーと同じマシン
            std::string gameHost = serverIp;
            if (foundPacket.gameHost != 0)
            {
                ENetAddress a{};
                a.host = foundPacket.gameHost;
                char buf[64] = {};
                if (enet_address_get_host_ip(&a, buf, sizeof(buf)) == 0) gameHost = buf;
            }

            // ゲームサーバーが確かめる鍵と、それを使う先を渡す
            network.SetSessionKey(foundPacket.sessionID, foundPacket.token,
                gameHost, foundPacket.gamePort);

            // 落ちても次の起動で戻れるように、鍵を取っておく
            SessionStore::Save(foundPacket.sessionID, foundPacket.token,
                gameHost, foundPacket.gamePort);

            if (!network.ConnectToGameServer())
            {
                Debug::Log("[MatchmakingScene] could not connect to the GameServer");
                SessionStore::Clear();   // 戻る先は無い
                state = MatchmakingState::Failed;
                return;
            }

            Debug::Log("[MatchmakingScene] connecting to GameServer: " + gameHost
                + ":" + std::to_string(foundPacket.gamePort));
            state = MatchmakingState::Found;
            finished = true;
        }
        break;

    case MatchmakingState::Failed:
        failTimer += dt;
        if (failTimer >= FAIL_SHOW)
        {
            toTitle = true;
            finished = true;
        }
        break;

    case MatchmakingState::Found:
        break;
    }
}

void MatchmakingScene::Draw(Graphics& g)
{
    using namespace UiParts;
    g.BeginHUD();

    switch (state)
    {
    case MatchmakingState::Idle:
    case MatchmakingState::Searching:
    {
        // 1秒ごとに点を1つ増やし、探している途中と固まった画面を見分けられるようにする。
        // 文字の幅がそろっていないフォントなので、空白で幅を合わせると左右に揺れる。
        // 点が3つのときの幅で左端を決めて固定する
        const float scale = 1.3f;
        int dots = (int)elapsed % 4;
        std::string full = std::string(UiText::SEARCHING) + "...";
        float left = (SCREEN_W - g.HudMeasure(full, scale).x) * 0.5f;
        g.HudText(std::string(UiText::SEARCHING) + std::string(dots, '.'), left, 110.0f,
            Rgba(1.0f, 1.0f, 1.0f, 1.0f), scale);
        ControlsPanel(g, 230.0f);
        CenterText(g, UiText::SEARCH_CANCEL, 560.0f, Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.75f);
        break;
    }
    case MatchmakingState::Found:
        CenterText(g, UiText::MATCH_FOUND, 300.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 1.6f);
        break;
    case MatchmakingState::Failed:
        CenterText(g, failNoOpponent ? UiText::NO_OPPONENT : UiText::SERVER_UNREACHABLE,
            280.0f, Rgba(1.0f, 0.5f, 0.3f, 1.0f), 1.3f);
        CenterText(g, UiText::RETURNING_TO_TITLE, 350.0f, Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.8f);
        break;
    }

    g.EndHUD();
}

bool MatchmakingScene::IsFinished() const
{
    return finished;
}

SceneType MatchmakingScene::GetNextScene() const
{
    // 取りやめた・失敗した探索は、試合ではなくタイトルへ戻る
    return toTitle ? SceneType::Title : SceneType::Game;
}

void MatchmakingScene::StartMatching()
{
    ENetHost* sharedHost = network.CreateMatchmakingHost();
    if (!sharedHost)
    {
        Debug::Log("[MatchmakingScene] could not create the ENet host");
        state = MatchmakingState::Failed;
        return;
    }

    if (!matchClient.Connect(sharedHost, serverIp, MATCH_PORT))
    {
        Debug::Log("[MatchmakingScene] could not connect to the matchmaking server");
        network.DestroyMatchmakingHost();
        state = MatchmakingState::Failed;
        return;
    }

    // モードを選ぶ画面は step3。それまでは1対1で並ぶ
    matchClient.JoinQueue(GameMode::Duel);
    state = MatchmakingState::Searching;
    elapsed = 0.0f;
    Debug::Log("[MatchmakingScene] matching started");
}