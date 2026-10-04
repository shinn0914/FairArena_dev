/**
 * @file Packets.h
 * @brief クライアント・サーバー間のパケット構造体定義。
 *        GameServer 側の Packets.h と構造を一致させること。
 */
#pragma once
#include <cstdint>
#include "PacketType.h"
#pragma pack(push, 1)

/// @brief PlayerInputPacket::viewTick counts server ticks in units of 1/256 tick.
static constexpr uint32_t VIEW_TICK_ONE = 256;

 // ========================================
 // クライアント → サーバー
 // ========================================

 /**
  * @struct PlayerInputPacket
  * @brief 毎フレーム送信するプレイヤーの位置・速度。
  */
struct PlayerInputPacket
{
    PacketType type = PacketType::PlayerInput;
    uint32_t tick;
    uint8_t  buttons[3];
    uint16_t yaw[3];
    uint16_t pitch[3];      // 追加：射撃方向の上下角
    uint16_t bufferTicks;   // 追加：相手を戻す tick 数（補間buffer÷tick）
    uint32_t viewTick[3];   ///< per input: the server tick of the opponent the client had
                            ///< on screen when it made that input (1/256 tick, 0 = none)
};

// ========================================
// サーバー → クライアント
// ========================================

/**
 * @struct GameStartPacket
 * @brief ゲーム開始時に送信されるパケット。playerID を含む。
 */
struct GameStartPacket
{
    PacketType type = PacketType::GameStart;
    uint8_t    playerID; ///< 0 or 1
    uint32_t graceMs;	///< how long the server holds a dropped slot.
                        ///< The client must outlast this, so that the server
                        ///< is the one that decides the match is over.
};

/**
 * @struct AuthState
 * @brief Authoritative sim state for the receiving player (Q16.16 raw).
 *        Raw is mandatory: float would round away low bits and cause
 *        false mismatches every tick.
 */
struct AuthState
{
    int32_t px, py, pz;   ///< position raw
    int32_t vx, vy, vz;   ///< velocity raw
    uint8_t onGround;
    uint8_t prevJump;     ///< SimState.prevJump (0/1)
    uint8_t pad[2];       ///< explicit padding, keeps layout obvious
    uint32_t wNextFireTick;  ///< WeaponState.nextFireTick
    uint32_t wReloadEndTick; ///< WeaponState.reloadEndTick
    int32_t  wAmmo;          ///< WeaponState.ammo
    int32_t  wReserve;       ///< WeaponState.reserve
    uint8_t  wWeaponId;      ///< WeaponState.weaponId
    uint8_t  wPrevReload;    ///< WeaponState.prevReload (0/1)
    uint8_t  wpad[2];        ///< keep layout obvious
};

/**
 * @struct GameStatePacket
 * @brief 毎フレーム送信される両プレイヤーの位置と HP。
 */
struct GameStatePacket
{
    PacketType type = PacketType::GameState;
    uint32_t lastSeq0; ///< Player0 の最後に処理した seq
    uint32_t lastSeq1; ///< Player1 の最後に処理した seq
    float p0x, p0y, p0z; ///< プレイヤー0 の位置
    float p1x, p1y, p1z; ///< プレイヤー1 の位置
    int   p0hp, p1hp;    ///< 各プレイヤーの HP
    uint16_t p0yaw, p1yaw;      ///< 各プレイヤーの向き(Angle16 raw)。モデル描画用
    uint16_t p0pitch, p1pitch;  ///< pitch (Angle16 raw). The tracer needs the vertical aim
    uint8_t p0Fired, p1Fired;   ///< この配信区間で発砲したか（銃声/エフェクト用）
    uint32_t seq;   ///< 送信連番（クライアントでロス検知）
    uint32_t atdDeltaMs;    ///< 適応時間遅延(ms) ※デバッグ表示
    uint8_t  atdInteracting; ///< 交戦中フラグ ※デバッグ表示
    uint8_t  atdFasterID;    ///< 速い側ID ※デバッグ表示
    uint32_t  authTick;   ///< tick that 'auth' corresponds to (this receiver only)
    AuthState auth;       ///< authoritative state of the receiving player
    uint16_t  roundRemainTicks; ///< remaining round time in ticks (ms would overflow u16 past 65s)
    uint32_t  serverTick;   ///< server sim tick the positions in this packet belong to
};

/**
 * @struct HitResultPacket
 * @brief 命中判定後にサーバーから送信されるパケット。
 */
struct HitResultPacket
{
    PacketType type = PacketType::HitResult;
    uint8_t targetID;   ///< 被弾したプレイヤーの ID
    int     damage;     ///< ダメージ量
    bool    isHeadshot; ///< ヘッドショットフラグ
    int     remainingHP; ///< 被弾後の残 HP
    uint32_t fireTick;  ///< shooter's tick of the shot; the client matches its hit prediction on it
};

/**
 * @struct GameEndPacket
 * @brief 勝敗確定時にサーバーから送信されるパケット。
 */
struct GameEndPacket
{
    PacketType type = PacketType::GameEnd;
    uint8_t    winnerID; ///< 勝利したプレイヤーの ID（0 or 1）
};

/// @brief GameEndPacket::winnerID: the match ended level
///        (round cap reached with an equal score). Layout is unchanged.
static constexpr uint8_t MATCH_DRAW = 0xFF;

/**
 * @struct PeerStatusPacket
 * @brief 相手が切断したことと、試合が終わるまでの猶予を残った側へ伝える。
 *        猶予中はサーバーがシムを止めるので、受け取った側も入力を止める。
 */
struct PeerStatusPacket
{
    PacketType type = PacketType::PeerStatus;
    uint8_t    disconnected;    ///< 1=相手が切断中
    uint16_t   graceRemainMs;   ///< 猶予の残り(ms)
};

/**
 * @struct RoundEndPacket
 * @brief ラウンド終了時にサーバーから送信されるパケット。
 *        ラウンド勝者と両プレイヤーの現在スコアを含む。
 */
struct RoundEndPacket {
    PacketType type = PacketType::RoundEnd;
    uint8_t roundWinnerID; ///< round winner (0/1), or ROUND_DRAW
    uint8_t p0Rounds;      ///< プレイヤー0の獲得ラウンド数
    uint8_t p1Rounds;      ///< プレイヤー1の獲得ラウンド数
    uint16_t intervalMs;   ///< interval length; the client counts it down locally
    ///< because GameState is not sent during the interval
};

/// @brief RoundEndPacket::roundWinnerID: nobody won this round (equal HP at time up).
static constexpr uint8_t ROUND_DRAW = 0xFF;

/**
 * @struct RoundStartPacket
 * @brief ラウンド開始時にサーバーから送信。クライアントの入力凍結を解除する。
 */
struct RoundStartPacket {
    PacketType type = PacketType::RoundStart;
};

/// @brief NetSim settings: degrade the target player's link (debug only).
///        Down and up are separate values, and the server applies each one
///        in a single place, so a delay is never charged twice.
struct NetSimPacket {
    PacketType type = PacketType::NetSim;
    uint8_t  targetID;       ///< player to degrade (0/1); the other is cleared
    uint8_t  enabled;        ///< 0 = off
    uint32_t downLatencyMs;  ///< server -> client, added delay
    uint32_t downJitterMs;   ///< server -> client, extra 0..jitter per packet
    uint32_t downLossPct;    ///< server -> client, drop rate (%)
    uint32_t upLatencyMs;    ///< client -> server, added delay
    uint32_t upJitterMs;     ///< client -> server, extra 0..jitter per packet
    uint32_t upLossPct;      ///< client -> server, drop rate (%)
};

/// @brief Obstacle AABB: center + half size, Q16.16 raw (deterministic).
struct MapObstacle { int32_t cx, cy, cz, hx, hy, hz; };

static constexpr int MAX_OBSTACLES = 16;

struct MapDataPacket {
    PacketType type = PacketType::MapData;
    uint8_t patternID;
    uint8_t count;
    MapObstacle obstacles[MAX_OBSTACLES];
};

struct MapSelectPacket {
    PacketType type = PacketType::MapSelect;
    uint8_t patternID;
};

/**
 * @struct JoinSessionPacket
 * @brief GameServer 接続直後に送り、どのセッションの誰かを名乗る。
 *        先着順ペアリングを廃し、再接続の土台にもなる。
 */
struct JoinSessionPacket
{
    PacketType type = PacketType::JoinSession;
    uint32_t   sessionID;
    uint64_t   token;
};

/**
 * @struct ResumeSessionPacket
 * @brief 再接続したクライアントへ送る。GameStart と違いスポーンへ戻さない。
 *        受け取った側は次の GameState の権威状態をそのまま採用する。
 */
struct ResumeSessionPacket
{
    PacketType type = PacketType::ResumeSession;
    uint8_t    playerID;
    uint8_t    p0Rounds;
    uint8_t    p1Rounds;
    uint32_t   graceMs;		///< as in GameStart. A client that restarted after a
                            ///< crash never saw GameStart, so it learns it here.

};

/// @brief MatchCancelledPacket::reason
static constexpr uint8_t CANCEL_NO_OPPONENT = 0;      ///< the other player never joined in time
static constexpr uint8_t CANCEL_UNKNOWN_SESSION = 1;  ///< no such session (server restarted, or the match is over)

/// @brief Server -> client: the match this client joined will not start, or no
///        longer exists. Sent just before the server disconnects the client, so
///        the client stops instead of treating it as a dropped line and retrying.
struct MatchCancelledPacket
{
    PacketType type = PacketType::MatchCancelled;
    uint8_t    reason;
};

#pragma pack(pop)

