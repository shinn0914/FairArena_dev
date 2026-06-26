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
    /// @brief 毎フレームの更新処理。
    void Update(float dt, Graphics& g) override;

    /// @brief 描画処理。
    void Draw(Graphics& g) override;

    /// @brief シーン終了フラグを返す。
    bool IsFinished() const override;

    /// @brief 次のシーンを返す（LobbyScene）。
    SceneType GetNextScene() const override;

    /// @brief マッチング後のネットワークロールを返す。
    NetworkRole GetNetworkRole() const;

    /// @brief マッチ相手のIPアドレスを返す。
    std::string GetOpponentIp() const;

    /// @brief マッチ相手のポート番号を返す。
    uint16_t GetOpponentPort() const;


private:
    /**
     * @brief マッチング開始処理。サーバーに接続して JoinQueue を送信する。
     */
    void StartMatching();

    NetworkManager& network;           ///< P2P接続確立に使用
    MatchmakingClient  matchClient;       ///< マッチメイキングサーバーとの通信
    std::string        serverIp;          ///< 接続先サーバーIP
    MatchmakingState   state;             ///< 現在の状態
    NetworkRole        role;              ///< マッチ後のロール（Host/Client）
    bool               finished = false;  ///< シーン終了フラグ

    std::string opponentIp;    ///< マッチ相手のIPアドレス
    uint16_t    opponentPort = 0; ///< マッチ相手のポート番号

    bool pendingDisconnect = false; ///< 次フレームで切断処理を行うフラグ
    MatchFoundPacket foundPacket{}; ///< 受信したマッチ成立パケット


    /** @brief P2Pホスト役のリスンポート */
    static constexpr uint16_t LISTEN_PORT = 7777;
};

