/**
 * @file MatchmakingScene.h
 * @brief マッチメイキング画面のシーンクラス。
 *        マッチ開始ボタンの表示・マッチング中の待機・マッチ成立後の遷移を管理する。
 */

#pragma once
#include "Scene.h"
#include "MatchmakingClient.h"
#include "NetworkManager.h"
#include <string>
#include <cstdint>

class Graphics;

/**
 * @enum MatchmakingState
 * @brief マッチメイキングシーンの状態。
 */
enum class MatchmakingState
{
    Idle,       ///< 初期状態: マッチ開始ボタンを表示
    Searching,  ///< マッチング中: サーバーに接続してマッチ待ち
    Found,      ///< マッチ成立: LobbyScene へ遷移
};
/**
 * @class MatchmakingScene
 * @brief マッチメイキングを行うシーン。
 *
 * Idle 状態でスペースキーを押すとマッチング開始。
 * MatchmakingClient 経由でサーバーに接続し、
 * MatchFound を受信したら NetworkManager に接続情報を渡して LobbyScene へ遷移する。
 */
class MatchmakingScene : public Scene
{
public:
    /**
    * @brief コンストラクタ。
    * @param graphics      グラフィクス参照
    * @param net           NetworkManager 参照（P2P接続確立に使用）
    * @param serverIp      マッチメイキングサーバーのIPアドレス
    */
    MatchmakingScene(Graphics& graphics, NetworkManager& net, const std::string& serverIp);

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override;

    /// @brief 次のシーン（GameScene）を返す。
    SceneType GetNextScene() const override;

private:
    /// @brief マッチング開始処理。マッチメイキングサーバーに接続する。
    void StartMatching();

    NetworkManager& network;     ///< NetworkManager 参照
    MatchmakingClient matchClient; ///< マッチメイキングサーバーとの通信
    std::string       serverIp;    ///< マッチメイキング・GameServer 共通 IP
    MatchmakingState  state;       ///< 現在の状態
    bool              finished = false; ///< シーン終了フラグ

    MatchFoundPacket  foundPacket{};       ///< 受信したマッチ成立パケット
    bool              pendingDisconnect = false; ///< マッチ成立後の遷移フラグ

    /// @brief マッチメイキングサーバーへの接続ポート
    static constexpr uint16_t MATCH_PORT = 7778;

    /// @brief GameServer の接続ポート
    static constexpr uint16_t GAME_PORT = 7777;
};

