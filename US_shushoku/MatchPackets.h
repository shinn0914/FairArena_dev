/**
 * @file MatchPackets.h
 * @brief クライアント側のマッチメイキングパケット構造体定義。
 */
#pragma once
#include <cstdint>
#include "MatchPacketType.h"
#pragma pack(push, 1)

 /**
  * @struct JoinQueuePacket
  * @brief マッチキュー参加要求パケット。
  */
struct JoinQueuePacket
{
    MatchPacketType type = MatchPacketType::JoinQueue;
    uint16_t port; ///< 予約（Phase3 では未使用）
};

/**
 * @struct MatchFoundPacket
 * @brief マッチ成立通知パケット。
 *        クライアントは受信後に serverIp:7777 へ接続する。
 */
struct MatchFoundPacket
{
    MatchPacketType type = MatchPacketType::MatchFound;
    uint32_t sessionID;   ///< 参加するセッション
    uint64_t token;       ///< このプレイヤーのスロットを証明する鍵
    uint8_t  slot;        ///< 0 or 1
};

#pragma pack(pop)