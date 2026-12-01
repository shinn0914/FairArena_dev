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
    uint64_t oldToken;    ///< 版3までの席の鍵（64bit）。版4からは使わず 0（並びを変えないために残す）
    uint8_t  slot;        ///< 席番号
    uint32_t gameHost;    ///< ゲームサーバーの IPv4（ENetAddress::host と同じ並び）。0 ならロビーと同じ住所
    uint16_t gamePort;    ///< ゲームサーバーのポート
    uint8_t  sessionToken[SESSION_TOKEN_BYTES];   ///< このプレイヤーの席を証明する鍵（256bit、版4から）
};

/// @brief RejectedPacket::reason
static constexpr uint8_t REJECT_VERSION = 0;   ///< 版が受け付ける範囲の外
static constexpr uint8_t REJECT_MODE = 1;      ///< まだ遊べないモード
static constexpr uint8_t REJECT_NO_SERVER = 2; ///< 組めたが、置けるゲームサーバーが10秒見つからなかった
static constexpr uint8_t REJECT_MAINTENANCE = 3; ///< 受付停止中（maintenance.flag）
static constexpr uint8_t REJECT_DUPLICATE = 4;   ///< 同じアカウントがほかの場所で並び直した（古い方を断る。B2c）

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

/// @brief ロビーが切断するときに付ける理由（enet_peer_disconnect の data）。
///        パケットの形は変えないので、版は上げない
static constexpr uint32_t LOBBY_BYE_RESTART = 1;   ///< 停止の合図で終わる。クライアントは繋ぎ直して並び直す

// サーバー同士の連絡（予約など）は Shared/Link/ServiceMessages.h にある

#pragma pack(pop)