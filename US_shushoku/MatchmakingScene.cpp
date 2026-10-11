/**
 * @file MatchmakingScene.cpp
 * @brief MatchmakingScene: search, connect to the GameServer, or go back to the title.
 */
#include "MatchmakingScene.h"
#include "Graphics.h"
#include "Input.h"
#include "Debug.h"
#include "SessionStore.h"
#include "UiParts.h"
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
}

void MatchmakingScene::Update(float dt, Graphics& g)
{
    switch (state)
    {
    case MatchmakingState::Idle:
        // Start searching straight away. The title already asked for a key,
        // so a second one here only made visitors wait.
        StartMatching();
        break;

    case MatchmakingState::Searching:
        elapsed += dt;
        // ESC: stop searching and go back to the title. Without this a
        // missing opponent left the search on screen with no way out.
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
        // Nobody came. With the demo bot always queued this means the servers
        // are down, so say so instead of searching for ever.
        if (elapsed >= SEARCH_TIMEOUT)
        {
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();
            pendingDisconnect = false;
            state = MatchmakingState::Failed;
            Debug::Log("[MatchmakingScene] matching timed out");
            break;
        }
        matchClient.Update();

        if (pendingDisconnect)
        {
            pendingDisconnect = false;

            // Free the matchmaking host before connecting to the GameServer
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();

            // Hand over the key the GameServer checks before connecting
            network.SetSessionKey(foundPacket.sessionID, foundPacket.token);

            // Keep the key so a crash can rejoin on the next launch
            SessionStore::Save(foundPacket.sessionID, foundPacket.token, serverIp);

            if (!network.ConnectToGameServer(serverIp.c_str(), GAME_PORT))
            {
                Debug::Log("[MatchmakingScene] could not connect to the GameServer");
                SessionStore::Clear();   // nothing to rejoin
                state = MatchmakingState::Failed;
                return;
            }

            Debug::Log("[MatchmakingScene] connecting to GameServer: " + serverIp);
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
        // One more dot each second, so a slow search and a frozen screen look
        // different. Pad with spaces to keep the centred text from wobbling.
        int dots = (int)elapsed % 4;
        std::string text = "SEARCHING FOR OPPONENT"
            + std::string(dots, '.') + std::string(3 - dots, ' ');
        CenterText(g, text, 110.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 1.3f);
        ControlsPanel(g, 230.0f);
        CenterText(g, "ESC: CANCEL", 560.0f, Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.75f);
        break;
    }
    case MatchmakingState::Found:
        CenterText(g, "MATCH FOUND!", 300.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 1.6f);
        break;
    case MatchmakingState::Failed:
        CenterText(g, "SERVER NOT RESPONDING", 280.0f, Rgba(1.0f, 0.5f, 0.3f, 1.0f), 1.3f);
        CenterText(g, "RETURNING TO TITLE", 350.0f, Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.8f);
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
    // A cancelled or failed search goes back to the title, not into a match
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

    // listenPort has been unused since Phase 3, so send 0
    matchClient.JoinQueue(0);
    state = MatchmakingState::Searching;
    elapsed = 0.0f;
    Debug::Log("[MatchmakingScene] matching started");
}