/**
 * @file NetworkManager.h
 * @brief ゲームサーバーとの通信を管理するクラス。
 *        Phase3 以降は専用サーバー接続のみをサポートする。
 */
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <cstdint>
#include <winsock2.h>
#include <enet/enet.h>
#include <functional>
#include<string>
#include "Net/Packets.h"

 /**
  * @class NetworkManager
  * @brief ゲームサーバーへの接続・送受信・コールバック管理を担う。
  */
class NetworkManager
{
public:
    ~NetworkManager();

    /**
     * @brief SetSessionKey で覚えたゲームサーバーに接続する。
     *        繋ぎ直しも同じ住所へ行うので、引数は取らない。
     * @return 成功した場合 true
     */
    bool ConnectToGameServer();

    /// @brief JoinSession で名乗る鍵と、繋ぐゲームサーバーの住所。
    ///        ConnectToGameServer より前に設定する（住所は MatchFound か session.txt から）。
    void SetSessionKey(uint64_t sessionID, uint64_t token,
        const std::string& gameHost, uint16_t gamePort);

    /// @brief 接続を切断し ENetHost を解放する。
    void Disconnect();

    /// @brief 毎フレーム呼び出してパケットを受信・ディスパッチする。
    void Update();

    /// @brief プレイヤー入力をサーバーに送信する。
    /// @param seq シーケンス番号
     /// @param timestamp クライアント送信時刻（ms）
    /// @param viewTick per input, the server tick of the opponent that was on
    ///        screen when the input was made (1/256 tick, 0 = none)
    void SendPlayerInput(uint32_t tick, const uint8_t buttons[3],
        const uint16_t yaw[3], const uint16_t pitch[3], uint16_t bufferTicks,
        const uint32_t viewTick[3]);


    /// @brief マッチメイキング用の一時 ENetHost を作成して返す。
    ENetHost* CreateMatchmakingHost();

    /// @brief CreateMatchmakingHost で作成したホストを破棄する。
    void DestroyMatchmakingHost();

    /// @brief サーバーに接続中か返す。
    bool IsConnected() const;

    // ========================================
    // コールバック（GameScene でセットする）
    // ========================================

    /// @brief ゲーム開始通知。席番号とモードを受け取る。
    /// @param graceMs サーバーが切断スロットを保持する時間
    std::function<void(uint8_t playerID, GameMode mode, uint32_t graceMs)> onGameStart;

    /// @brief 毎フレームの GameState 受信。
    std::function<void(const GameStatePacket&)>    onGameState;

    /// @brief 命中結果受信。
    std::function<void(const HitResultPacket&)>    onHitResult;

    /// @brief 勝敗確定受信。勝ったチーム（MATCH_DRAW なら引き分け）を受け取る。
    std::function<void(uint8_t winnerTeam)>        onGameEnd;

    /// @brief ラウンド終了時に呼ばれるコールバック。
    /// @param roundWinnerTeam このラウンドを取ったチーム（ROUND_DRAW なら引き分け）
    /// @param teamRounds チームごとの獲得ラウンド数（MAX_TEAMS 個）
    /// @param intervalMs 次ラウンドまでのインターバル長(ms)
    std::function<void(uint8_t roundWinnerTeam, const uint8_t* teamRounds,
        uint16_t intervalMs)> onRoundEnd;

    /// @brief ラウンド開始（インターバル終了）時に呼ばれるコールバック。
    std::function<void()>                          onRoundStart;

    /// @brief サーバーへの接続が確立したとき。
    std::function<void()>                          onPeerConnected;

    /// @brief サーバーから切断されたとき。
    std::function<void()>                          onPeerDisconnected;

    /// @brief The server says the match will not start, or no longer exists.
    ///        A disconnect follows; treat it as final, not as a dropped line.
    std::function<void(uint8_t reason)>            onMatchCancelled;

    /// @brief 相手の接続状態が変わった。第2引数は猶予の残り(ms)
    std::function<void(bool disconnected, uint16_t graceMs)> onPeerStatus;

    /// @brief サーバーとの RTT(ms) を返す（ENet 計測値。未接続時 0）。
    uint32_t GetRTT() const;

    /// @brief 試合途中への復帰。席番号・モード・チームごとのラウンド数を受け取る。
    std::function<void(uint8_t playerID, GameMode mode, const uint8_t* teamRounds,
        uint32_t graceMs)> onResumeSession;

    /// @brief Send the NetSim settings to the server (debug). Down is server to
    ///        client and up is client to server; each only touches its own direction.
    void SendNetSim(uint8_t targetID, bool enabled,
        uint32_t downLatencyMs, uint32_t downJitterMs, uint32_t downLossPct,
        uint32_t upLatencyMs, uint32_t upJitterMs, uint32_t upLossPct);

    double GetBandwidthKBps() const { return bandwidthKBps; }
    double GetPktPerSec() const { return pktPerSec; }

    std::function<void(const MapDataPacket&)> onMapData;
    void SendMapSelect(uint8_t patternID);

    


private:
    /**
     * @brief パケットを信頼性付き／なしで送信する。
     * @param data     送信データ
     * @param size     データサイズ
     * @param reliable true: 信頼性あり（TCP 相当）
     */
    void SendRaw(const void* data, size_t size, bool reliable = true);

    /**
     * @brief 受信パケットをパケット種別に応じてコールバックへ転送する。
     * @param data パケットデータ先頭
     * @param size パケットサイズ
     */
    void DispatchPacket(const uint8_t* data, size_t size);

    ENetHost* host = nullptr; ///< ゲームサーバーとの通信用ホスト
    ENetHost* matchHost = nullptr; ///< マッチメイキング用一時ホスト
    ENetPeer* peer = nullptr; ///< サーバーへのピア接続
    bool      connected = false;   ///< 接続中フラグ

    uint64_t    joinSessionID = 0;   ///< MatchFound で受け取ったセッション（64bit）
    uint64_t    joinToken = 0;       ///< 同スロットの鍵
    std::string gameHost;            ///< 繋ぐゲームサーバーの住所（繋ぎ直しもここへ）
    uint16_t    gamePort = 0;        ///< 同じくポート

    double bwBytesAccum = 0; int pktAccum = 0; double bwWindowStartMs = 0;
    double bandwidthKBps = 0; double pktPerSec = 0;
};

