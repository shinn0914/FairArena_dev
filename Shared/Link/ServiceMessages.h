#pragma once
#include <cstdint>
#include "Net/GameMode.h"
#include "Net/SessionToken.h"

/**
 * @file ServiceMessages.h
 * @brief サーバー同士（ゲームサーバー・ロビー ⇔ マッチメイカー）の連絡の取り決め。
 *        クライアントは使わない。TcpLink.h の区切り（長さ＋種類＋中身）に載せて送る。
 *
 *        接続する側は最初に SvcHello を送る。受ける側はサーバー同士の版を確かめ、
 *        違えば SvcHelloAck(拒否) を返して切る。その後は役割ごとのメッセージになる。
 *          ゲームサーバー：Register → 毎秒 Load、Reserve を受けて ReserveResult、試合が終われば SessionClosed
 *          ロビー　　　　：LobbyRegister → Ticket / CancelTicket、Matched か TicketFailed を受ける
 */

/// @brief サーバー同士の連絡の版。形を変えて EC2 に入れるときに 1 つ上げる。
///        クライアント向けの PROTOCOL_VERSION とは別に数える
///        2：Reserve と Matched の席の鍵を 256bit に（H）
///        3：並び券にアカウント・強さ・表示名を、予約に表示名を足した（B2c）。ロビー・マッチメイカー・ゲームサーバーを一緒に入れる
static constexpr uint16_t INTERNAL_VERSION = 3;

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
    Lobby = 2,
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

    Ticket = 20,        ///< ロビー → マッチメイカー：並び券（1人に1枚）
    CancelTicket = 21,  ///< ロビー → マッチメイカー：並び券の取り消し（並んでいた人が切断した）
    Matched = 22,       ///< マッチメイカー → ロビー：組めた。1人に1通
    TicketFailed = 23,  ///< マッチメイカー → ロビー：断った（理由はクライアント向けの REJECT_* と同じ値）
    LobbyRegister = 24, ///< ロビー → マッチメイカー：名札（Hello の直後に1回）
};

/// @brief SvcHelloAck / SvcRegisterAck / SvcReserveResult の reason
static constexpr uint8_t SVC_OK = 0;
static constexpr uint8_t SVC_BAD_VERSION = 1;    ///< サーバー同士の版が違う
static constexpr uint8_t SVC_BAD_HASH = 2;       ///< 同じ版なのに決定論のハッシュが違う（ビルドの取り違え）
static constexpr uint8_t SVC_FULL = 3;           ///< 定員いっぱい
static constexpr uint8_t SVC_DUPLICATE = 4;      ///< 同じセッション ID の予約が既にある
static constexpr uint8_t SVC_NOT_ACCEPTING = 5;  ///< 受付停止中（S3 の入れ替え）
static constexpr uint8_t SVC_BAD_MESSAGE = 6;    ///< 手順や大きさがおかしい

/// @brief SvcTicket::flags（版3、B2c）
static constexpr uint8_t SVC_TICKET_TEST = 1;    ///< 試験用アカウント（参加券の TICKET_TEST）

/// @brief SvcSessionClosed::how
static constexpr uint8_t CLOSED_FINISHED = 0;    ///< 決着した（猶予切れも含む）
static constexpr uint8_t CLOSED_EXPIRED = 1;     ///< 全員そろわないまま予約が期限切れ

#pragma pack(push, 1)

struct SvcHello
{
    uint16_t internalVersion = INTERNAL_VERSION;
    LinkRole role;
    uint32_t buildHash;      ///< 決定論のハッシュ（[DetTest] と同じ値）。ロビーはシムを持たないので 0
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
    uint8_t  tokens[MAX_PLAYERS][SESSION_TOKEN_BYTES];   ///< 席ごとの鍵。モードの人数分だけ使う
    char     names[MAX_PLAYERS][PLAYER_NAME_MAX];        ///< 席ごとの表示名（ゲストは空）。名前の一覧でクライアントへ渡す（版3、B2c）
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

struct SvcLobbyRegister
{
    uint64_t instanceId;    ///< ロビーが起動するたびに作る乱数。券は「名札＋券番号」で見分ける。
                            ///< マッチメイカーが再起動して振る番号が変わっても、同じロビーだと分かる
};

struct SvcTicket
{
    uint32_t ticketId;       ///< ロビーが振る通し番号。同じ券が2回届いても1枚として扱う
    uint16_t clientVersion;  ///< クライアントの版。版とモードが同じ人どうしで組む
    GameMode mode;
    // ---- ここから版3（B2c）。参加券を確かめたロビーが入れる。ゲストは accountId が 0 で、ほかも 0 ----
    int64_t  accountId;
    uint8_t  flags;          ///< SVC_TICKET_TEST
    float    mu, sigma;      ///< そのモードの強さ（強さによる組み合わせ、B2e で使う）
    char     name[PLAYER_NAME_MAX];   ///< 表示名（ASCII。終わりの 0 は無くてもよい）
};

struct SvcCancelTicket
{
    uint32_t ticketId;
};

struct SvcMatched
{
    uint32_t ticketId;
    uint64_t sessionID;
    uint8_t  token[SESSION_TOKEN_BYTES];   ///< この人の席の鍵
    uint8_t  slot;
    uint32_t gameHost;       ///< MatchFoundPacket と同じ（0 = ロビーと同じ住所）
    uint16_t gamePort;
};

struct SvcTicketFailed
{
    uint32_t ticketId;
    uint8_t  reason;         ///< REJECT_*（Net/MatchPackets.h）。ロビーはそのまま Rejected に載せる
};

#pragma pack(pop)
