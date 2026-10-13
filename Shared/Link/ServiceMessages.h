#pragma once
#include <cstdint>
#include "Net/GameMode.h"

/**
 * @file ServiceMessages.h
 * @brief サーバー同士（ゲームサーバー・ロビー ⇔ マッチメイカー）の連絡の取り決め。
 *        クライアントは使わない。TcpLink.h の区切り（長さ＋種類＋中身）に載せて送る。
 *
 *        接続する側は最初に SvcHello を送る。受ける側はサーバー同士の版を確かめ、
 *        違えば SvcHelloAck(拒否) を返して切る。その後は役割ごとのメッセージになる。
 */

 /// @brief サーバー同士の連絡の版。形を変えて EC2 に入れるときに 1 つ上げる。
 ///        クライアント向けの PROTOCOL_VERSION とは別に数える
static constexpr uint16_t INTERNAL_VERSION = 1;

/// @brief マッチメイカーの待ち受けポート。127.0.0.1 だけで待ち受ける（外からは届かない）
static constexpr uint16_t MATCHMAKER_LINK_PORT = 7790;

/// @brief 何も届かないまま、これだけ過ぎたら切れたとみなす
static constexpr double LINK_TIMEOUT_MS = 3000.0;
/// @brief 生きていることを知らせる間隔（Load か Ping のどちらかを必ず送る）
static constexpr double LINK_HEARTBEAT_MS = 1000.0;

/// @brief 接続してきた側の役割
enum class LinkRole : uint8_t
{
    GameServer = 1,
    Lobby = 2,      ///< S1b で使う
};

/// @brief サーバー同士のメッセージの種類（区切りの3バイト目）
enum class SvcType : uint8_t
{
    Hello = 1,          ///< 接続した側 → 受ける側：版・役割・ハッシュ
    HelloAck = 2,       ///< 受ける側 → 接続した側：拒否のときだけ送り、直後に切る
    Ping = 3,           ///< どちらからでも：生きている知らせ（中身なし）

    Register = 10,      ///< ゲーム → マッチメイカー：版・ポート・定員・対応モード
    RegisterAck = 11,   ///< マッチメイカー → ゲーム：受付（サーバー番号）か拒否
    Load = 12,          ///< ゲーム → マッチメイカー：毎秒の空き状況
    Reserve = 13,       ///< マッチメイカー → ゲーム：この試合を置いてほしい
    ReserveResult = 14, ///< ゲーム → マッチメイカー：受けたか断ったか
    SessionClosed = 15, ///< ゲーム → マッチメイカー：試合が終わった・予約が消えた
};

/// @brief SvcHelloAck / SvcRegisterAck / SvcReserveResult の reason
static constexpr uint8_t SVC_OK = 0;
static constexpr uint8_t SVC_BAD_VERSION = 1;    ///< サーバー同士の版が違う
static constexpr uint8_t SVC_BAD_HASH = 2;       ///< 同じ版なのに決定論のハッシュが違う（ビルドの取り違え）
static constexpr uint8_t SVC_FULL = 3;           ///< 定員いっぱい
static constexpr uint8_t SVC_DUPLICATE = 4;      ///< 同じセッション ID の予約が既にある
static constexpr uint8_t SVC_NOT_ACCEPTING = 5;  ///< 受付停止中（S3 の入れ替え）
static constexpr uint8_t SVC_BAD_MESSAGE = 6;    ///< 手順や大きさがおかしい

/// @brief SvcSessionClosed::how
static constexpr uint8_t CLOSED_FINISHED = 0;    ///< 決着した（猶予切れも含む）
static constexpr uint8_t CLOSED_EXPIRED = 1;     ///< 全員そろわないまま予約が期限切れ

#pragma pack(push, 1)

struct SvcHello
{
    uint16_t internalVersion = INTERNAL_VERSION;
    LinkRole role;
    uint32_t buildHash;      ///< 決定論のハッシュ（[DetTest] と同じ値）
};

struct SvcHelloAck
{
    uint8_t accepted;
    uint8_t reason;
};

struct SvcRegister
{
    uint16_t clientVersion;  ///< このゲームサーバーが話すクライアント向けの版（PROTOCOL_VERSION）
    uint16_t gamePort;       ///< クライアントが繋ぐ UDP ポート
    uint32_t publicHost;     ///< クライアントが繋ぐ IPv4（ENetAddress::host の並び）。0 ならロビーと同じ住所
    uint16_t capacity;       ///< 同時に持てる試合の数（予約中を含む）
    uint8_t  modeMask;       ///< 遊べるモード（1 << GameMode）。ルールができたモードだけ立てる
};

struct SvcRegisterAck
{
    uint8_t  accepted;
    uint8_t  reason;
    uint16_t serverId;       ///< マッチメイカーが振った番号（ログ用）
};

struct SvcLoad
{
    uint16_t sessions;       ///< 動いている試合
    uint16_t pending;        ///< 予約中（全員そろう前）
    uint16_t players;        ///< 試合中の人数
    uint8_t  accepting;      ///< 1 = 新しい予約を受ける（0 は S3 の受付停止）
    float    loopHz;         ///< 以下は [STAT] と同じ値（DB 設計図の SERVER_METRIC）
    float    workAvgMs;
    float    kbOutPerSec;
};

struct SvcReserve
{
    uint64_t sessionID;
    GameMode mode;
    uint64_t tokens[MAX_PLAYERS];   ///< 席ごとの鍵。モードの人数分だけ使う
};

struct SvcReserveResult
{
    uint64_t sessionID;
    uint8_t  accepted;
    uint8_t  reason;
};

struct SvcSessionClosed
{
    uint64_t sessionID;
    uint8_t  how;            ///< CLOSED_FINISHED / CLOSED_EXPIRED
};

#pragma pack(pop)
