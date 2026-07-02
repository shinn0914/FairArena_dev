/**
 * @file MatchPackets.h
 * @brief マッチメイキングサーバーのパケット構造体定義。
 *        クライアント向け ENet パケットとサーバー間 TCP パケットを含む。
 */
#pragma once
#include "MatchPacketType.h"
#pragma pack(push, 1)

 // ========================================
 // クライアント → MatchmakingServer（ENet）
 // ========================================

 /**
  * @struct JoinQueuePacket
  * @brief マッチキューへの参加要求パケット。
  */
struct JoinQueuePacket
{
    MatchPacketType type = MatchPacketType::JoinQueue;
    uint16_t port; ///< 予約（Phase3 では未使用）
};

/**
 * @struct MatchFoundPacket
 * @brief マッチ成立通知パケット。
 *        Phase3 以降クライアントは serverIp:7777 に直接接続するため追加情報は不要。
 */
struct MatchFoundPacket
{
    MatchPacketType type = MatchPacketType::MatchFound;
};

// ========================================
// MatchmakingServer → GameServer（TCP 内部通信）
// ========================================

/**
 * @struct SessionStartPacket
 * @brief MatchmakingServer が GameServer にセッション開始を要求するパケット。
 *        TCP ポート 7780 で送受信する。
 */
struct SessionStartPacket
{
    uint32_t sessionID; ///< MatchmakingServer が発行するセッション識別子
};

/**
 * @struct SessionReadyPacket
 * @brief GameServer が SessionStart に対して返すパケット。
 */
struct SessionReadyPacket
{
    uint32_t sessionID; ///< 対応するセッション識別子
    uint8_t  accepted;  ///< 1: 受付OK, 0: 拒否
};

#pragma pack(pop)