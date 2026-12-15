#pragma once
#include<cstdint>
#include<cstddef>
#include"Net/GameMode.h"
#include"Net/SessionToken.h"

/// @brief クライアント向けの通信の版。ロビー（マッチング）とゲームサーバーの両方で使う。
///        通信の形を変えて EC2 に入れるときに 1 つ上げる。審査版（形の変わる前）を 1 とみなす。
///        版番号は、版を持つパケットの種類の直後（2〜3バイト目）に置く。
///        ほかの欄の並びが変わっても、版番号だけは同じ位置で読めるようにするため。
///        3：MapData に全席の出現地点を足した（step4）
///        4：GameState に上りのロス、セッショントークンを 256bit に（H。H2 で上りのロスを
///           パケットのロスに変えたが、並びと大きさは同じなので版は上げていない）
///        5：ロビーとゲームサーバーとの通信を暗号化（S。握手のあとは全部 Net/SecureChannel.h で包む）
///        6：ClientStats（クライアント → サーバー、1秒ごとの回線の数字）と Kicked（サーバー → クライアント、
///           試合から外したこと）を足し、クライアントも申告するバッファを上限で切る（管理と検知の段 M3）
///        7：LeaveMatch（クライアント → サーバー、自分で試合から抜ける）と JoinSession の leave を足し、
///           2対2・4人戦は切れた人の席を試合の終わりまで空けておく（GameStart の graceMs が 0）
///        PlayerConn（サーバー → クライアント）は版を上げずに足した。今までのクライアントとボットは、
///        知らない種類のパケットを読み捨てるので、知らせが出ないだけで遊べる（N3 の引っ越しと同じ考え方）
///        8：シムの決まり（動きの加速と摩擦、ダメージ、リコイル、ばらつき）を変えた。片方だけ古いと予測と
///           判定が食い違うので、版で断る。パケットの大きさは同じで、AuthState の詰め物の1つを wRecoil に、
///           PlayerView の fired を「撃ったか」から「撃ったときのリコイルの進み」に変えた
static constexpr uint16_t PROTOCOL_VERSION = 8;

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
	MatchCancelled = 15,	///< サーバー→クライアント：入った試合は始まらない。この後で接続を切る
	ClientStats = 16,	///< クライアント→サーバー：1秒ごとの回線とフレームの数字（管理ページに出すだけ。版6）
	Kicked = 17,		///< サーバー→クライアント：不正な操作が見つかったので試合から外す。この後で接続を切る（版6）
	LeaveMatch = 18,	///< クライアント→サーバー：自分で試合から抜ける。席は戻れなくなり、試合は決着がつくまで続く（版7）
	PlayerConn = 19,	///< サーバー→クライアント：ほかの人の接続が切れた・戻った・抜けた・外された（キルログと得点の印に出す）
	PlayerNames = 20,	///< サーバー→クライアント：席ごとの表示名。GameStart・ResumeSession の後に1回（B2c）
};

/// @brief 障害物の AABB：中心と半分の大きさ。Q16.16 の生の値（決定論）。
struct MapObstacle { int32_t cx, cy, cz, hx, hy, hz; };

static constexpr int MAX_OBSTACLES = 16;
/// @brief PlayerInputPacket::viewTick は、サーバーの tick を 1/256 tick 単位で数える。
static constexpr uint32_t VIEW_TICK_ONE = 256;

struct GameStartPacket
{
	PacketType type = PacketType::GameStart;
	uint8_t playerID;	///< 席番号（0〜モードの人数-1）
	GameMode mode;		///< 試合のモード。チームは TeamOf(mode, 席) で決まる
	uint32_t graceMs;	///< 切断した席をサーバーが空けておく時間。
	///< クライアントはこれより長く待つこと。試合が終わったと
	///< 決めるのを、サーバーの側にするため。
	///< GRACE_UNTIL_END（0）なら試合が終わるまで（2対2・4人戦、版7）
};

/// @brief GameStart・ResumeSession の graceMs：切れた人の席を、試合が終わるまで空けておく（2対2・4人戦、版7）
static constexpr uint32_t GRACE_UNTIL_END = 0;

/**
 * @struct PlayerInputPacket
 * @brief 1 tick 分のクライアントの入力。前の2 tick 分も重ねて送る
 *        （信頼性の無い送り方なので、失われたパケットは次のパケットで補う）。
 */
struct PlayerInputPacket
{
	PacketType type = PacketType::PlayerInput;
	uint32_t tick;
	uint8_t  buttons[3];
	uint16_t yaw[3];
	uint16_t pitch[3];      // 追加：射撃方向の上下角
	uint16_t bufferTicks;   // 追加：相手を戻す tick 数（補間buffer÷tick）
	uint32_t viewTick[3];   ///< 入力ごとに、その入力を作ったときに画面に出していた相手の
	///< サーバー tick（1/256 tick 単位、0 は無し）
};

/**
 * @struct AuthState
 * @brief 受け取るプレイヤー本人の、権威を持つシムの状態（Q16.16 の生の値）。
 *        生の値でなければならない。float にすると下の桁が丸められ、
 *        毎 tick ありもしない食い違いが出る。
 */
struct AuthState
{
	int32_t px, py, pz;   ///< 位置（生の値）
	int32_t vx, vy, vz;   ///< 速度（生の値）
	uint8_t onGround;
	uint8_t prevJump;     ///< SimState.prevJump の値（0/1）
	uint8_t pad[2];       ///< 明示的な詰め物。並びを分かりやすくする
	uint32_t wNextFireTick;  ///< WeaponState.nextFireTick の値
	uint32_t wReloadEndTick; ///< WeaponState.reloadEndTick の値
	int32_t  wAmmo;          ///< WeaponState.ammo の値
	int32_t  wReserve;       ///< WeaponState.reserve の値
	uint8_t  wWeaponId;      ///< WeaponState.weaponId の値
	uint8_t  wPrevReload;    ///< WeaponState.prevReload の値（0/1）
	uint8_t  wRecoil;        ///< WeaponState.recoil の値
	uint8_t  wpad;           ///< 並びを分かりやすくする詰め物
};

/// @brief GameState に載せる1人分の見た目（全員に同じ内容を送る）。
struct PlayerView
{
	float    x, y, z;       ///< 描画用の位置
	uint16_t yaw;           ///< 向き（Angle16 raw）。モデル描画用
	uint16_t pitch;         ///< 上下の向き（Angle16 raw）。曳光弾の向きに使う
	uint8_t  hp;            ///< 0〜100
	uint8_t  fired;         ///< この配信区間で発砲したか（銃声/エフェクト用）。0 は撃っていない、撃ったら 1＋リコイルの進み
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
	uint32_t serverTick;   ///< このパケットの位置が属する、サーバーのシムの tick
	uint16_t roundRemainTicks; ///< ラウンドの残り時間（tick）。ms だと 65秒を超えたところで u16 があふれる
	// ATD の3つは受け取る人ごとの値（step6）。名前は2人用のころのまま
	uint32_t atdDeltaMs;    ///< 受け取る人への適応時間遅延(ms) ※デバッグ表示
	uint8_t  atdInteracting; ///< 受け取る人が誰かと交戦中か ※デバッグ表示
	uint8_t  atdFasterID;    ///< 遅延を合わせている相手の席（255 は無し） ※デバッグ表示
	uint8_t  outLossPct;     ///< 受け取る人の上りのパケットのロス(%)。直近約60個の入力のパケットの抜け（VALORANT の Outgoing Packet Loss、H2）
	uint32_t  authTick;   ///< auth が対応する tick（受け取る本人の分だけ）
	AuthState auth;       ///< 受け取るプレイヤー本人の、権威を持つ状態
	uint8_t  playerCount; ///< 後ろの players に入っている人数
	PlayerView players[MAX_PLAYERS];   ///< 席の順。送るのは playerCount 人分だけ
};

/// @brief players より前の部分の大きさ。players は最後の欄で、pack(1) なので後ろに隙間は無い
static constexpr size_t GAME_STATE_HEADER_SIZE = sizeof(GameStatePacket) - sizeof(PlayerView) * MAX_PLAYERS;
/// @brief n 人分を送るときの GameState の長さ
constexpr size_t GameStateWireSize(int n) { return GAME_STATE_HEADER_SIZE + sizeof(PlayerView) * (size_t)n; }

// 数字は学習資料とプロトコル定義書に載せている。変わったら資料も直す
static_assert(sizeof(PlayerView) == 18, "PlayerView layout changed");
static_assert(GameStateWireSize(2) == 107, "GameState for a duel changed size");
static_assert(GameStateWireSize(MAX_PLAYERS) == 143, "GameState for four changed size");

struct HitResultPacket
{
	PacketType type = PacketType::HitResult;
	uint8_t shooterID;  ///< 撃った人の席。4人では「自分が撃たれていない＝自分が当てた」とは限らない
	uint8_t targetID;
	int     damage;
	bool    isHeadshot;
	int     remainingHP;
	uint32_t fireTick;  ///< 撃った人のその射撃の tick。クライアントは自分の命中予測をこれで突き合わせる
};

struct GameEndPacket
{
	PacketType type = PacketType::GameEnd;
	uint8_t winnerTeam;   ///< 勝ったチーム。引き分けは MATCH_DRAW
};

/// @brief GameEndPacket::winnerTeam：引き分けで試合が終わった
///        （得点が並んだままラウンドの上限に届いた）。並びは変えていない。
static constexpr uint8_t MATCH_DRAW = 0xFF;
/// @brief GameEndPacket::winnerTeam：ありえない入力（段1）で誰かを外したので、試合ごと終えた。勝ちも負けもない（B2d-1）。
///        版を上げずに足した。今までのクライアントは自分のチームと違うので「負け」と出す
static constexpr uint8_t MATCH_VOID = 0xFE;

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
	uint16_t intervalMs;   ///< 合間の長さ。合間の間は GameState を送らないので、
	///< クライアントが自分で数える
};

/// @brief RoundEndPacket::roundWinnerTeam：このラウンドは誰も取っていない（時間切れで HP が並んだ）。
static constexpr uint8_t ROUND_DRAW = 0xFF;

struct RoundStartPacket {
	PacketType type = PacketType::RoundStart;
};

/// @brief NetSim の設定：指定したプレイヤーの回線を悪くする（デバッグ専用）。
///        下りと上りは別々の値で、サーバーはそれぞれを1か所でだけ掛けるので、
///        遅延を二重に数えることはない。
struct NetSimPacket {
	PacketType type = PacketType::NetSim;
	uint8_t  targetID;       ///< 悪くするプレイヤー（席）。ほかの人の設定はそのまま（step6）
	uint8_t  enabled;        ///< 0 は無効
	uint32_t downLatencyMs;  ///< サーバー→クライアント、足す遅延
	uint32_t downJitterMs;   ///< サーバー→クライアント、パケットごとに 0〜jitter を足す
	uint32_t downLossPct;    ///< サーバー→クライアント、捨てる割合（%）
	uint32_t upLatencyMs;    ///< クライアント→サーバー、足す遅延
	uint32_t upJitterMs;     ///< クライアント→サーバー、パケットごとに 0〜jitter を足す
	uint32_t upLossPct;      ///< クライアント→サーバー、捨てる割合（%）
};

/// @brief 出現地点。足元の (x, z) と、最初に向く方向（Angle16。0 が +Z、16384 が +X）。
///        サーバーのマップの定義（MapPatterns.h）と MapData の両方で使う
struct SpawnPoint { int16_t x, z; uint16_t yaw; };

struct MapDataPacket {
	PacketType type = PacketType::MapData;
	uint8_t patternID;
	uint8_t count;
	MapObstacle obstacles[MAX_OBSTACLES];
	SpawnPoint spawns[MAX_PLAYERS];	///< 席ごとの出現地点（このマップ × 試合のモード）。step4 で足した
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
	uint8_t    token[SESSION_TOKEN_BYTES];   ///< 席の鍵（256bit、版4から）
	uint8_t    leave = 0;   ///< 1 なら戻らずに抜ける（切れた後に「抜ける」を選んだ。サーバーは CANCEL_LEFT を返して切る。版7）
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
	uint32_t   graceMs;		///< GameStart と同じ。落ちて起動し直したクライアントは
	///< GameStart を見ていないので、ここで知る。
};

/// @brief MatchCancelledPacket::reason の値
static constexpr uint8_t CANCEL_NO_OPPONENT = 0;      ///< 相手が時間内に入ってこなかった
static constexpr uint8_t CANCEL_UNKNOWN_SESSION = 1;  ///< そのセッションは無い（サーバーが起動し直したか、試合が終わった）
static constexpr uint8_t CANCEL_VERSION = 2;          ///< JoinSession の版が違う（古いクライアント）
static constexpr uint8_t CANCEL_LEFT = 3;             ///< JoinSession の leave を受け付けた。その席は抜けた扱いになった（版7）

/// @brief サーバー→クライアント：このクライアントが入った試合は始まらない、またはもう無い。
///        サーバーが接続を切る直前に送る。クライアントは回線が切れたと思って
///        繋ぎ直し続けるのではなく、その場で止まる。
struct MatchCancelledPacket
{
	PacketType type = PacketType::MatchCancelled;
	uint8_t    reason;
};

/// @brief ClientStatsPacket::flags の印
static constexpr uint8_t CLIENT_STATS_BOT = 1;     ///< 送り手はボット（LoadTestClient）
static constexpr uint8_t CLIENT_STATS_RELAY = 2;   ///< 送り手は 443 番の中継を通っている（N2b）

/**
 * @struct ClientStatsPacket
 * @brief クライアント → サーバー、1秒ごと（信頼しない送り方）。クライアントが測った回線とフレームの数字。
 *        管理ページに出すだけで、判定には使わない（クライアントの申告なので）。
 *        小数は 0.1 刻みの整数で送る（Net/ClientStats.h の PackClientStats・UnpackClientStats）。
 */
struct ClientStatsPacket
{
	PacketType type = PacketType::ClientStats;
	uint16_t rttMs;               ///< ENet の往復時間(ms)
	uint16_t rttJitter10;         ///< ENet の往復時間のばらつき（0.1ms）
	uint16_t arrivalJitter10;     ///< 試合の状態の届き方の揺れ（0.1ms、RFC 3550 の式）
	uint16_t inLoss10;            ///< 下りのパケットのロス（0.1%）
	uint16_t fps10;               ///< クライアントの FPS（0.1）。ボットは 0
	uint16_t tickRate10;          ///< 届いた試合の状態の Server Tick Rate（0.1）
	uint8_t  flags;               ///< CLIENT_STATS_BOT・CLIENT_STATS_RELAY
};
static_assert(sizeof(ClientStatsPacket) == 14, "ClientStatsPacket layout changed");

/// @brief KickedPacket::reason の値（外すのは M4 の検知から）
static constexpr uint8_t KICK_INVALID_INPUT = 0;   ///< ありえない入力（段1）
static constexpr uint8_t KICK_REPEATED = 1;        ///< 疑わしい操作が続いた（段2）

/**
 * @struct KickedPacket
 * @brief サーバー → クライアント（信頼する送り方）：不正な操作が見つかったので、この試合から外す。
 *        サーバーはこの後で接続を切り、その席の鍵も無効にする（A2 で戻れない）。
 *        クライアントは繋ぎ直さず、案内を出してタイトルへ戻る。
 */
struct KickedPacket
{
	PacketType type = PacketType::Kicked;
	uint8_t    reason;
};

/// @brief LeaveMatchPacket::reason の値（管理ページに出すだけ）
static constexpr uint8_t LEAVE_MENU = 0;           ///< 試合中のメニューから抜けた
static constexpr uint8_t LEAVE_NOT_RETURNING = 1;  ///< 切れた後に「戻らない」を選んだ

/**
 * @struct LeaveMatchPacket
 * @brief クライアント → サーバー（信頼する送り方）：自分で試合から抜ける（版7）。
 *        サーバーはその席を「抜けた」にして接続を切る。席は戻れなくなり、毎ラウンド倒れた扱いになる。
 *        試合はほかの人で決着がつくまで続ける。つながっていないときは JoinSession の leave で伝える
 */
struct LeaveMatchPacket
{
	PacketType type = PacketType::LeaveMatch;
	uint8_t    reason = LEAVE_MENU;
};

/// @brief PlayerConnPacket::state の値
static constexpr uint8_t PCONN_DROPPED = 0;   ///< 接続が切れた（戻れる）
static constexpr uint8_t PCONN_BACK = 1;      ///< 再接続で戻った
static constexpr uint8_t PCONN_LEFT = 2;      ///< 自分で抜けた（戻れない）
static constexpr uint8_t PCONN_KICKED = 3;    ///< 検知で外された（戻れない）

/**
 * @struct PlayerConnPacket
 * @brief サーバー → クライアント（信頼する送り方）：ほかの人の接続の変化。
 *        2対2・4人戦では試合を止めずに続けるので、これが無いと、切れた人は毎ラウンド倒れているようにしか見えない。
 *        戻った人には、ResumeSession の後に、今いない人の分をまとめて送る（いない間の知らせは届いていない）
 */
struct PlayerConnPacket
{
	PacketType type = PacketType::PlayerConn;
	uint8_t    slot;    ///< 誰の（席）
	uint8_t    state;   ///< PCONN_*
};

/**
 * @struct PlayerNamesPacket
 * @brief サーバー → クライアント（信頼する送り方）：席ごとの表示名（B2c）。GameStart と ResumeSession の後に1回送る。
 *        ログインして参加券で並んだ人は表示名、ゲスト（ボットを含む）は空（クライアントが「ゲスト3」のように出す）。
 *        知らない種類として読み捨てる古いクライアントは、今までどおり P1〜P4 のまま（版は上げない）
 */
struct PlayerNamesPacket
{
	PacketType type = PacketType::PlayerNames;
	char       names[MAX_PLAYERS][PLAYER_NAME_MAX];   ///< ASCII。終わりの 0 は無くてもよい
};

#pragma pack(pop)