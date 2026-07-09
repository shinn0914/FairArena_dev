#pragma once
#include <enet/enet.h>
#include "ServerPlayer.h"

/**
 * @class GameSession
 * @brief 1試合分のゲーム状態を管理する。
 *        2クライアントの入力を受け取り、当たり判定・勝敗判定を行う。
 */
class GameSession
{
public:
    /**
     * @brief コンストラクタ
     * @param p0 プレイヤー0 の ENetPeer
     * @param p1 プレイヤー1 の ENetPeer
     */
    GameSession(ENetPeer* p0, ENetPeer* p1);

    /**
     * @brief ゲーム開始通知（GameStart パケット）を両クライアントに送信する。
     */
    void Start();

    /**
     * @brief 毎フレームの更新処理。GameState をブロードキャストする。
     * @param host ENetHost（パケット送信に使用）
     */
    void Update(ENetHost* host);

    /**
     * @brief パケット受信処理。PlayerInput / ShootInput を処理する。
     * @param peer  送信元ピア
     * @param packet 受信パケット（呼び出し元で destroy すること）
     */
    void OnReceive(ENetPeer* peer, ENetPacket* packet);

    /**
     * @brief クライアント切断時の処理。セッションを終了状態にする。
     * @param peer 切断したピア
     */
    void OnDisconnect(ENetPeer* peer);

    /**
     * @brief 指定ピアがこのセッションに属するか判定する。
     * @param peer 確認するピア
     * @return 属する場合 true
     */
    bool HasPeer(ENetPeer* peer) const;

    /**
     * @brief セッションが終了しているか返す。
     * @return 終了している場合 true
     */
    bool IsFinished() const;

private:
    /**
     * @brief 両プレイヤーの位置・HP を GameState パケットで送信する。
     * @param host ENetHost
     */
    void BroadcastGameState(ENetHost* host);

    ENetPeer* peers[2];   ///< 各クライアントのピア
    ServerPlayer players[2]; ///< 各プレイヤーのサーバー状態
    bool         finished = false; ///< セッション終了フラグ

    /// ラウンド状態
    int p0Rounds = 0;
    int p1Rounds = 0;
    float intervalTimer = 0.0f;
    bool inInterval = false;
    static constexpr int MAX_ROUNDS = 10;
    static constexpr float INTERVAL_TIME = 3.0f;
};