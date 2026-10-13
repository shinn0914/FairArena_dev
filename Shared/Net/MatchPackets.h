/**
 * @file MatchPackets.h
 * @brief マッチメイキングサーバーのパケット構造体定義。
 *        クライアント向け ENet パケットとサーバー間 TCP パケットを含む。
 *
 *        クライアント向けの3つ（JoinQueue・MatchFound・Rejected）は入口のパケット。
 *        新旧の版のクライアントを同じロビーで受けるため、形は変えず、欄は後ろに足すだけにする。
 *        受け取る側は「知っている長さ以上なら読む」。後ろに足された欄は読み飛ばされる。
 */
#pragma once
#include "Net/MatchPacketType.h"
#include "Net/Packets.h"     // PROTOCOL_VERSION
#include "Net/GameMode.h"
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
    uint16_t version = PROTOCOL_VERSION;   ///< 審査版までは未使用の port（常に 0）だった位置
    GameMode mode = GameMode::Duel;        ///< 並びたいモード
};

/**
 * @struct MatchFoundPacket
 * @brief マッチ成立通知。GameServer で本人確認するための鍵と、繋ぐゲームサーバーの住所を含む。
 */
struct MatchFoundPacket
{
    MatchPacketType type = MatchPacketType::MatchFound;
    uint16_t version = PROTOCOL_VERSION;   ///< 違えばクライアントは繋がずに止める（サーバーの入れ忘れ）
    uint64_t sessionID;   ///< 参加するセッション（64bit）
    uint64_t token;       ///< このプレイヤーのスロットを証明する鍵
    uint8_t  slot;        ///< 席番号
    uint32_t gameHost;    ///< ゲームサーバーの IPv4（ENetAddress::host と同じ並び）。0 ならロビーと同じ住所
    uint16_t gamePort;    ///< ゲームサーバーのポート
};

/// @brief RejectedPacket::reason
static constexpr uint8_t REJECT_VERSION = 0;   ///< 版が受け付ける範囲の外
static constexpr uint8_t REJECT_MODE = 1;      ///< まだ遊べないモード

/**
 * @struct RejectedPacket
 * @brief ロビーが並ぶのを断った。直後に切断する。
 *        受け付ける版の範囲を載せるので、クライアントは古いか新しいかを判断できる。
 */
struct RejectedPacket
{
    MatchPacketType type = MatchPacketType::Rejected;
    uint8_t  reason;
    uint16_t minVersion;   ///< ロビーが受け付ける最小の版
    uint16_t maxVersion;   ///< ロビーが受け付ける最大の版
};

// ========================================
// MatchmakingServer → GameServer（TCP 内部通信）
// サーバー同士の連絡は S1 で作り直す。1b ではセッション ID の幅だけ広げる
// ========================================

/**
 * @struct SessionStartPacket
 * @brief MatchmakingServer → GameServer。両スロットの鍵を預ける。
 */
struct SessionStartPacket
{
    uint64_t sessionID;
    uint64_t token0;
    uint64_t token1;
};

/**
 * @struct SessionReadyPacket
 * @brief GameServer が SessionStart に対して返すパケット。
 */
struct SessionReadyPacket
{
    uint64_t sessionID; ///< 対応するセッション識別子
    uint8_t  accepted;  ///< 1: 受付OK, 0: 拒否
};

#pragma pack(pop)