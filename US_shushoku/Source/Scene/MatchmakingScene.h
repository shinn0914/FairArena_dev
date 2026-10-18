/**
 * @file MatchmakingScene.h
 * @brief マッチングの画面：開いたらすぐに相手を探し、
 *        見つかったらゲームサーバーに繋いで GameScene へ渡す。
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
 * @brief マッチングの画面が今どの段階か。
 */
enum class MatchmakingState
{
    Idle,       ///< 開いたところ。最初の更新で探し始める
    Searching,  ///< マッチングサーバーの列に並び、試合が決まるのを待っている
    Found,      ///< 決まって、ゲームサーバーに繋いでいる
    Failed,     ///< サーバーに届かなかった。知らせを出してからタイトルへ
};

/**
 * @class MatchmakingScene
 * @brief キーを待たずに相手を探す（タイトル画面でもうキーを押してもらっている）。
 *        ESC、誰も見つからない探索、届かないサーバーは、どれもタイトルへ戻る。
 *        無人の展示機がこの画面で止まったままにならないようにするため。
 */
class MatchmakingScene : public Scene
{
public:
    /**
     * @brief コンストラクタ。
     * @param graphics  描画
     * @param net       NetworkManager。ゲームサーバーに繋ぐのに使う
     * @param serverIp  マッチングサーバーとゲームサーバーの住所
     */
    MatchmakingScene(Graphics& graphics, NetworkManager& net, const std::string& serverIp);

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override;

    /// @brief 決まったら GameScene、取りやめや失敗の後はタイトル。
    SceneType GetNextScene() const override;

private:
    /// @brief マッチングサーバーに繋いで、列に並ぶ。
    void StartMatching();

    NetworkManager& network;
    MatchmakingClient matchClient;
    std::string       serverIp;
    MatchmakingState  state;
    bool              finished = false;

    MatchFoundPacket  foundPacket{};
    bool              pendingDisconnect = false; ///< 試合が決まった。次の更新で抜ける
    bool              pendingReject = false;     ///< ロビーに断られた。ENet の処理が終わってから畳む

    float elapsed = 0.0f;     ///< 探している秒数
    float failTimer = 0.0f;   ///< 失敗の知らせを出している秒数
    bool  toTitle = false;    ///< 試合ではなくタイトルへ戻る
    bool  failNoOpponent = false; ///< 失敗の理由。true＝30秒探して誰もいなかった、false＝サーバーに繋がらなかった
    bool  lobbyLost = false;      ///< 探している途中でロビーとの接続が切れ、繋ぎ直している
    float lobbyLostElapsed = 0.0f; ///< 切れてからの秒数

    /// @brief 誰も見つからない探索を諦めるまでの秒数。デモのボットがいつも並んでいるので、
    ///        実際にこれが効くのはサーバーが落ちているときだけ。
    static constexpr float SEARCH_TIMEOUT = 30.0f;
    /// @brief 失敗の知らせを出しておく秒数。その後タイトルへ戻る。
    static constexpr float FAIL_SHOW = 3.0f;
    /// @brief ロビーが切れてから繋ぎ直しを試す長さ。ロビーの再起動は1〜2秒で済む
    static constexpr float LOBBY_RETRY_WINDOW = 10.0f;

    static constexpr uint16_t MATCH_PORT = 7778;  ///< マッチングサーバー（ロビー）のポート
    // ゲームサーバーの住所とポートは MatchFound で受け取る
};