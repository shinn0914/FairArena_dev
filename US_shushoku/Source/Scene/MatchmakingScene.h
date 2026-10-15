/**
 * @file MatchmakingScene.h
 * @brief The matchmaking screen: searches for an opponent as soon as it opens,
 *        then connects to the GameServer and hands over to GameScene.
 */

#pragma once
#include "Scene/Scene.h"
#include "Network/MatchmakingClient.h"
#include "Network/NetworkManager.h"
#include <string>
#include <cstdint>

class Graphics;

/**
 * @enum MatchmakingState
 * @brief Where the matchmaking screen is.
 */
enum class MatchmakingState
{
    Idle,       ///< just opened; searching starts on the first update
    Searching,  ///< queued on the matchmaking server, waiting for a match
    Found,      ///< matched and connecting to the GameServer
    Failed,     ///< could not reach a server; shows a message, then the title
};

/**
 * @class MatchmakingScene
 * @brief Searches for an opponent without waiting for a key, since the title
 *        screen already asked for one. ESC, a search that finds nobody and a
 *        server that cannot be reached all lead back to the title, so an
 *        unattended exhibition machine never sticks on this screen.
 */
class MatchmakingScene : public Scene
{
public:
    /**
     * @brief Constructor.
     * @param graphics  graphics
     * @param net       NetworkManager, used to connect to the GameServer
     * @param serverIp  address of the matchmaking server and the GameServer
     */
    MatchmakingScene(Graphics& graphics, NetworkManager& net, const std::string& serverIp);

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override;

    /// @brief GameScene once matched; the title after a cancel or a failure.
    SceneType GetNextScene() const override;

private:
    /// @brief Connect to the matchmaking server and join the queue.
    void StartMatching();

    NetworkManager& network;
    MatchmakingClient matchClient;
    std::string       serverIp;
    MatchmakingState  state;
    bool              finished = false;

    MatchFoundPacket  foundPacket{};
    bool              pendingDisconnect = false; ///< a match arrived; leave on the next update
    bool              pendingReject = false;     ///< ロビーに断られた。ENet の処理が終わってから畳む

    float elapsed = 0.0f;     ///< seconds spent searching
    float failTimer = 0.0f;   ///< seconds the failure message has been up
    bool  toTitle = false;    ///< leaving for the title instead of a match
    bool  failNoOpponent = false; ///< 失敗の理由。true＝30秒探して誰もいなかった、false＝サーバーに繋がらなかった
    bool  lobbyLost = false;      ///< 探している途中でロビーとの接続が切れ、繋ぎ直している
    float lobbyLostElapsed = 0.0f; ///< 切れてからの秒数

    /// @brief Give up on a search that finds nobody. The demo bot is always
    ///        queued, so in practice this fires only when the servers are down.
    static constexpr float SEARCH_TIMEOUT = 30.0f;
    /// @brief How long the failure message stays up before the title returns.
    static constexpr float FAIL_SHOW = 3.0f;
    /// @brief ロビーが切れてから繋ぎ直しを試す長さ。ロビーの再起動は1〜2秒で済む
    static constexpr float LOBBY_RETRY_WINDOW = 10.0f;

    static constexpr uint16_t MATCH_PORT = 7778;  ///< matchmaking server
    // ゲームサーバーの住所とポートは MatchFound で受け取る
};