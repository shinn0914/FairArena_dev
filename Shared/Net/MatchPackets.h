/**
 * @file MatchPackets.h
 * @brief マッチメイキングサーバーのパケット構造体定義。
 *        クライアント向け ENet パケットとサーバー間 TCP パケットを含む。
 */
#pragma once
#include "Net/MatchPacketType.h"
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
 * @brief マッチ成立通知。GameServer で本人確認するための鍵を含む。
 */
struct MatchFoundPacket
{
    MatchPacketType type = MatchPacketType::MatchFound;
    uint32_t sessionID;   ///< 参加するセッション
    uint64_t token;       ///< このプレイヤーのスロットを証明する鍵
    uint8_t  slot;        ///< 0 or 1
};

// ========================================
// MatchmakingServer → GameServer（TCP 内部通信）
// ========================================

/**
 * @struct SessionStartPacket
 * @brief MatchmakingServer → GameServer。両スロットの鍵を預ける。
 */
struct SessionStartPacket
{
    uint32_t sessionID;
    uint64_t token0;
    uint64_t token1;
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