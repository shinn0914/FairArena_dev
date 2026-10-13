#pragma once
#include<cstdint>
#include<cstddef>
#include"Net/GameMode.h"

/// @brief クライアント向けの通信の版。ロビー（マッチング）とゲームサーバーの両方で使う。
///        通信の形を変えて EC2 に入れるときに 1 つ上げる。審査版（形の変わる前）を 1 とみなす。
///        版番号は、版を持つパケットの種類の直後（2〜3バイト目）に置く。
///        ほかの欄の並びが変わっても、版番号だけは同じ位置で読めるようにするため。
static constexpr uint16_t PROTOCOL_VERSION = 2;

#pragma pack(push,1)

enum class PacketType :uint8_t
{
	GameStart = 1,
	PlayerInput = 2,
	ShootInput = 3,
	GameState = 4,
	HitResult = 5,
	GameEnd = 6,
	RoundEnd = 7,
	RoundStart = 8,
	NetSim = 9,	///< クライアント→サーバー: 疑似ネット設定（デバッグ）
	MapData = 10,	///< server→client: 選択マップのジオメトリ
	MapSelect = 11,	///< client→server: 開発用マップ選択
	PeerStatus = 12, ///< server→client: 相手の接続状態と猶予残り
	JoinSession = 13, ///< client→server: セッションIDとトークンで本人確認
	ResumeSession = 14, ///< server→client: 試合途中への復帰
	MatchCancelled = 15,	///< server->client: the joined match will not start; a disconnect follows
};

/// @brief Obstacle AABB: center + half size, Q16.16 raw (deterministic).
struct MapObstacle { int32_t cx, cy, cz, hx, hy, hz; };

static constexpr int MAX_OBSTACLES = 16;
/// @brief PlayerInputPacket::viewTick counts server ticks in units of 1/256 tick.
static constexpr uint32_t VIEW_TICK_ONE = 256;

struct GameStartPacket
{
	PacketType type = PacketType::GameStart;
	uint8_t playerID;	///< 席番号（0〜モードの人数-1）
	GameMode mode;		///< 試合のモード。チームは TeamOf(mode, 席) で決まる
	uint32_t graceMs;	///< how long the server holds a dropped slot.
	///< The client must outlast this, so that the server
	///< is the one that decides the match is over.
};

/**
 * @struct PlayerInputPacket
 * @brief Client input for a tick, with the 2 previous ticks as redundancy
 *        (unreliable transport, so a lost packet is covered by the next one).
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

/// @brief GameState に載せる1人分の見た目（全員に同じ内容を送る）。
struct PlayerView
{
	float    x, y, z;       ///< 描画用の位置
	uint16_t yaw;           ///< 向き（Angle16 raw）。モデル描画用
	uint16_t pitch;         ///< 上下の向き（Angle16 raw）。曳光弾の向きに使う
	uint8_t  hp;            ///< 0〜100
	uint8_t  fired;         ///< この配信区間で発砲したか（銃声/エフェクト用）
};

/**
 * @struct GameStatePacket
 * @brief 毎 tick の配信。構造体は最大人数分の大きさだが、送るのは
 *        playerCount 人分だけ（GameStateWireSize）。受け取る側は、人数が
 *        MAX_PLAYERS 以下で、長さがぴったり一致することを確かめてからコピーする。
 */
struct GameStatePacket
{
	PacketType type = PacketType::GameState;
	uint32_t seq;   ///< 送信連番（クライアントでロス検知）
	uint32_t serverTick;   ///< server sim tick the positions in this packet belong to
	uint16_t roundRemainTicks; ///< remaining round time in ticks (ms would overflow u16 past 65s)
	uint32_t atdDeltaMs;    ///< 適応時間遅延(ms) ※デバッグ表示
	uint8_t  atdInteracting; ///< 交戦中フラグ ※デバッグ表示
	uint8_t  atdFasterID;    ///< 速い側の席 ※デバッグ表示
	uint32_t  authTick;   ///< tick that 'auth' corresponds to (this receiver only)
	AuthState auth;       ///< authoritative state of the receiving player
	uint8_t  playerCount; ///< 後ろの players に入っている人数
	PlayerView players[MAX_PLAYERS];   ///< 席の順。送るのは playerCount 人分だけ
};

/// @brief players より前の部分の大きさ。players は最後の欄で、pack(1) なので後ろに隙間は無い
static constexpr size_t GAME_STATE_HEADER_SIZE = sizeof(GameStatePacket) - sizeof(PlayerView) * MAX_PLAYERS;
/// @brief n 人分を送るときの GameState の長さ
constexpr size_t GameStateWireSize(int n) { return GAME_STATE_HEADER_SIZE + sizeof(PlayerView) * (size_t)n; }

// 数字は学習資料とプロトコル定義書に載せている。変わったら資料も直す
static_assert(sizeof(PlayerView) == 18, "PlayerView layout changed");
static_assert(GameStateWireSize(2) == 106, "GameState for a duel changed size");
static_assert(GameStateWireSize(MAX_PLAYERS) == 142, "GameState for four changed size");

struct HitResultPacket
{
	PacketType type = PacketType::HitResult;
	uint8_t shooterID;  ///< 撃った人の席。4人では「自分が撃たれていない＝自分が当てた」とは限らない
	uint8_t targetID;
	int     damage;
	bool    isHeadshot;
	int     remainingHP;
	uint32_t fireTick;  ///< shooter's tick of the shot; the client matches its hit prediction on it
};

struct GameEndPacket
{
	PacketType type = PacketType::GameEnd;
	uint8_t winnerTeam;   ///< 勝ったチーム。引き分けは MATCH_DRAW
};

/// @brief GameEndPacket::winnerTeam: the match ended level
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

struct RoundEndPacket {
	PacketType type = PacketType::RoundEnd;
	uint8_t roundWinnerTeam;          ///< このラウンドを取ったチーム。引き分けは ROUND_DRAW
	uint8_t teamRounds[MAX_TEAMS];    ///< チームごとの獲得ラウンド数
	uint16_t intervalMs;   ///< interval length; the client counts it down locally
	///< because GameState is not sent during the interval
};

/// @brief RoundEndPacket::roundWinnerTeam: nobody won this round (equal HP at time up).
static constexpr uint8_t ROUND_DRAW = 0xFF;

struct RoundStartPacket {
	PacketType type = PacketType::RoundStart;
};

/// @brief NetSim settings: degrade the target player's link (debug only).
///        Down and up are separate values, and the server applies each one
///        in a single place, so a delay is never charged twice.
struct NetSimPacket {
	PacketType type = PacketType::NetSim;
	uint8_t  targetID;       ///< player to degrade (seat); everyone else is cleared
	uint8_t  enabled;        ///< 0 = off
	uint32_t downLatencyMs;  ///< server -> client, added delay
	uint32_t downJitterMs;   ///< server -> client, extra 0..jitter per packet
	uint32_t downLossPct;    ///< server -> client, drop rate (%)
	uint32_t upLatencyMs;    ///< client -> server, added delay
	uint32_t upJitterMs;     ///< client -> server, extra 0..jitter per packet
	uint32_t upLossPct;      ///< client -> server, drop rate (%)
};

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
	uint16_t   version = PROTOCOL_VERSION;   ///< 違えばサーバーは CANCEL_VERSION で断る
	uint64_t   sessionID;   ///< 64bit。マッチングを再起動しても前の試合と重ならない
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
	GameMode   mode;		///< GameStart と同じ。起動し直したクライアントは GameStart を見ていない
	uint8_t    teamRounds[MAX_TEAMS];   ///< チームごとの獲得ラウンド数
	uint32_t   graceMs;		///< as in GameStart. A client that restarted after a
	///< crash never saw GameStart, so it learns it here.
};

/// @brief MatchCancelledPacket::reason
static constexpr uint8_t CANCEL_NO_OPPONENT = 0;      ///< the other player never joined in time
static constexpr uint8_t CANCEL_UNKNOWN_SESSION = 1;  ///< no such session (server restarted, or the match is over)
static constexpr uint8_t CANCEL_VERSION = 2;          ///< JoinSession の版が違う（古いクライアント）

/// @brief Server -> client: the match this client joined will not start, or no
///        longer exists. Sent just before the server disconnects the client, so
///        the client stops instead of treating it as a dropped line and retrying.
struct MatchCancelledPacket
{
	PacketType type = PacketType::MatchCancelled;
	uint8_t    reason;
};

#pragma pack(pop)