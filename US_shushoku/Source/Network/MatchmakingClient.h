/**
 * @file MatchmakingClient.h
 * @brief マッチメイキングサーバーへの接続・通信を管理するクライアントクラス。
 */

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <cstdint>
#include <winsock2.h>
#include <enet/enet.h>
#include <functional>
#include <string>
#include "Net/MatchPackets.h"

 /**
  * @class MatchmakingClient
  * @brief マッチメイキングサーバーに接続し、マッチ成立通知を受け取るクラス。
  *
  * 使用手順:
  *  1. Connect() でサーバーに接続
  *  2. JoinQueue() でマッチ待ちキューに参加
  *  3. 毎フレーム Update() を呼ぶ
  *  4. onMatchFound コールバックでマッチ成立を受け取る
  */
class MatchmakingClient
{
public:
    /**
     * @brief マッチ成立時に呼ばれるコールバック。
     * @param packet マッチ成立パケット（接続先IP・ポート・ホスト役かどうか）
     */
    std::function<void(const MatchFoundPacket& packet)> onMatchFound;

    /**
     * @brief マッチメイキングサーバーに接続する。
     * @param serverIp  接続先サーバーのIPアドレス
     * @param port      接続先ポート番号（デフォルト: 7778）
     * @return 接続に成功した場合 true
     */
    bool Connect(const std::string& serverIp, uint16_t port = 7778);
    /**
     * @brief マッチ待ちキューへの参加パケットを送信する。
     * @param listenPort 自分がホスト役になったときに使用するポート番号
     */
    void JoinQueue(uint16_t listenPort);

    /**
     * @brief 受信パケットを処理する。毎フレーム呼び出す。
     */
    void Update();

    /**
     * @brief サーバーとの接続を切断する。
     */
    void Disconnect();

    /**
     * @brief サーバーに接続中かどうかを返す。
     * @return 接続中の場合 true
     */
    bool IsConnected() const;

    /// @brief 外部から ENetHost を受け取って接続する。
    bool Connect(ENetHost* sharedHost, const std::string& serverIp, uint16_t port = 7778);

private:
    /**
     * @brief 受信したパケットを種別に応じて処理する。
     * @param data パケットデータ
     * @param size パケットサイズ
     */
    void DispatchPacket(const uint8_t* data, size_t size);

    ENetHost* host = nullptr; ///< ENet ホスト
    ENetPeer* peer = nullptr; ///< サーバーへのピア接続
    bool connected = false;   ///< 接続状態フラグ

};

