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

    /// @brief ロビーに断られた（版やモードが合わない）、または MatchFound の版が違った。
    ///        理由は RejectedPacket::reason の値（REJECT_VERSION など）。この後は繋がない。
    ///        minVer〜maxVer はサーバーが受け付ける版（分からなければ 0）。画面で ver を見せるのに使う
    std::function<void(uint8_t reason, uint16_t minVer, uint16_t maxVer)> onRejected;

    /**
     * @brief マッチメイキングサーバーに接続する。
     * @param serverIp  接続先サーバーのIPアドレス
     * @param port      接続先ポート番号（デフォルト: 7778）
     * @return 接続に成功した場合 true
     */
    bool Connect(const std::string& serverIp, uint16_t port = 7778);
    /**
    * @brief マッチ待ちキューへの参加パケットを送信する。版番号は自動で入る。
    * @param mode 並びたいモード
    */
    void JoinQueue(GameMode mode);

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

    /**
     * @brief 切れたロビーへ、Connect と同じ住所で繋ぎ直す。待たずに戻る。
     *        繋がると Update() の中で IsConnected() が true になる。並び直すのは呼び出し側。
     * @return 接続の要求を出せたら true
     */
    bool Reconnect();

    /// @brief Reconnect() の接続を待っている途中か
    bool IsConnecting() const { return connecting; }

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
    bool connecting = false;  ///< Reconnect() の接続を待っている
    ENetAddress address{};    ///< 繋いだ先（Reconnect で使う）

};

