#pragma once
#include <enet/enet.h>
#include"ServerPlayer.h"

/// @class GameSession
/// @brief 2クライアント間の1試合を管理するクラス
class GameSession
{
public:
    /// @brief コンストラクタ
    /// @param p0 プレイヤー0のピア
    /// @param p1 プレイヤー1のピア
    GameSession(ENetPeer* p0, ENetPeer* p1);

    /// @brief ゲーム開始通知を送信する
    void Start();

    /// @brief 毎フレームの更新処理
    /// @param host ENetHost
    void Update(ENetHost* host);

    /// @brief パケット受信処理
    /// @param peer 送信元ピア
    /// @param packet 受信パケット
    void OnReceive(ENetPeer* peer, ENetPacket* packet);

    /// @brief 切断処理
    /// @param peer 切断したピア
    void OnDisconnect(ENetPeer* peer);

    /// @brief 指定ピアがこのセッションに属するか
    /// @param peer 確認するピア
    bool HasPeer(ENetPeer* peer) const;

    /// @brief セッションが終了しているか
    bool IsFinished() const;

private:
    void BroadcastGameState(ENetHost* host);

    ENetPeer* peers[2];   ///< 2クライアントのピア
    ServerPlayer players[2];
    bool      finished = false; ///< セッション終了フラグ
};