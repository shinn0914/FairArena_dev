#pragma once
#include <cstddef>
#include <cstdint>

/**
 * @file AdminMessages.h
 * @brief 各サーバー → ランクサーバー（127.0.0.1:7791）の取り決め。管理ページの数字を集める（管理と検知の段 M2）。
 *        TcpLink.h の区切り（長さ＋種類＋中身）に載せて送る。クライアントは使わない。
 *
 *        つないだら最初に AdminHello を1回、その後は毎秒 Metrics と、起きたときの Event、停止の合図で終わるときに Bye を送る。
 *        ゲームサーバーは、試合ごとに毎秒の MatchLive、終わりの MatchSummary、つながりの ConnEvent も送る（版2、M3）。
 *        ゲームサーバーは、検知の Detection と、試合の様子と要約の後ろに付けた検知の数も送る（版3、M4）。
 *        ゲームサーバーは、試合の終わりに席ごとの通信量 MatchTraffic も送る（版4、A1）。
 *        マッチメイカーは、試合を組んだ知らせ MatchCreated と、終わりの知らせ MatchClosed を送る（版5、B2c）。
 *        ランクサーバーが返すのは、この2つを DB に書き終えたときの Ack だけ（ほかは版が違えば切るだけ）。
 *        ゲームサーバーは、要約の後ろに1人ずつの成績を足し、要約も Ack が来るまで持って送り直す（版6、B2d-1）。
 *        ランクサーバーが止まっていても、各サーバーは今までどおり動き、つながっていない間の数字は捨てる。
 *
 *        Metrics の中身は、Hello の kind で決まる構造体1つ（どれも最初に AdminProc を持つ）。
 *        数え物（試合が決まった数など）は「この1秒の数」、CPU の時間だけは起動してからの合計で送る
 *        （ランクサーバーが前の値との差から使用率を出す。1回分が抜けても狂わない）。
 */

 /// @brief ランクサーバーの待ち受けポート。127.0.0.1 だけで待ち受ける（外からは届かない）
static constexpr uint16_t ADMIN_LINK_PORT = 7791;

/// @brief この連絡口の版。形を変えたら 1 つ上げる（マッチメイカーとの INTERNAL_VERSION とは別に数え、
///        ゲームの試合には関係しないので、ずれても管理ページに出ないだけ）
///        2：試合の様子（MatchLive）・試合の要約（MatchSummary）・つながりの出来事（ConnEvent）を足した（M3）
///        3：検知（Detection）を足し、試合の様子と要約の後ろに検知のモードと席ごとの検知の数を足した（M4）
///        4：試合の通信量（MatchTraffic）を足した（A1）。版3のランクサーバーは知らない種類で切るので、ランクサーバーを先に入れる
///        5：組んだ知らせ（MatchCreated）・終わりの知らせ（MatchClosed）と、その返事（Ack）を足した（B2c）。ランクサーバーを先に入れる
///        6：試合の要約の後ろに1人ずつの成績を足し、要約も返事（Ack）まで持つようにした（B2d-1）。ランクサーバーを先に入れる
///        7：試合の要約の後ろに、リプレイの大きさと SHA-256 を足した（R2）。ランクサーバーを先に入れる
static constexpr uint16_t ADMIN_LINK_VERSION = 7;

/// @brief ランクサーバーが受ける、いちばん古い版。版2は種類を足しただけなので、版1のサーバー
///        （青緑の入れ替えで残っている古い組など）からの数字もそのまま受ける
///        版3で試合の様子と要約の後ろに足した検知の分は、版2のサーバーからは届かないので 0 のまま読む
static constexpr uint16_t ADMIN_LINK_MIN_VERSION = 1;

/// @brief サーバーの種類
enum class ServiceKind : uint8_t
{
    GameServer = 1,
    Lobby = 2,
    MatchMaker = 3,
    Relay = 4,
};

/// @brief メッセージの種類（区切りの3バイト目）
enum class AdminType : uint8_t
{
    Hello = 1,      ///< つないだら最初に1回
    Metrics = 2,    ///< 毎秒
    Bye = 3,        ///< 停止の合図で終わるときに1回（中身なし）。来ないまま切れたら「止まっている」
    Event = 4,      ///< 起きたとき（AdminEventHead ＋ 文）。つながっていない間の分は、つながったら送る
    MatchLive = 5,      ///< ゲームサーバーだけ：試合ごとに毎秒（AdminMatchLive）。つながっていない間は捨てる（版2）
    MatchSummary = 6,   ///< ゲームサーバーだけ：試合の終わりに1回（AdminMatchSummary）。つながっていない間は溜める（版2）。版6から Ack まで持つ
    ConnEvent = 7,      ///< ゲームサーバーだけ：切断・復帰・猶予切れ・引っ越し（AdminConnEvent）。溜める（版2）
    Detection = 8,      ///< ゲームサーバーだけ：検知（AdminDetection）。種類ごとに最初の数回と、外す線を越えたとき。溜める（版3）
    MatchTraffic = 9,   ///< ゲームサーバーだけ：試合の終わりに席ごとに1つ（AdminSeatTraffic）。要約の後に送る。溜める（版4、A1）
    MatchCreated = 10,  ///< マッチメイカーだけ：試合を組み、ゲームサーバーが予約を受けた（AdminMatchCreated）。Ack まで持つ（版5、B2c）
    MatchClosed = 11,   ///< マッチメイカーだけ：その試合が終わった・そろわないまま消えた（AdminMatchClosed）。Ack まで持つ（版5）
    Ack = 12,           ///< ランクサーバー → マッチメイカー：上の2つを DB に書き終えた（AdminAck）（版5）。ゲームサーバーへは試合の要約（版6）
};

/// @brief 出来事の文の長さの上限（バイト）
static constexpr size_t ADMIN_EVENT_MAX_TEXT = 400;

#pragma pack(push, 1)

struct AdminHello
{
    uint16_t    linkVersion = ADMIN_LINK_VERSION;
    ServiceKind kind;
    uint16_t    port;             ///< 見分けに使うポート（ゲームサーバーは UDP の口、ロビーは 7778 など）
    uint64_t    instanceId;       ///< 起動するたびに作る乱数。変わったら「起動し直した」と数える
    int64_t     startedMs;        ///< 起動した時刻（UNIX ミリ秒）
    uint16_t    clientVersion;    ///< クライアント向けの版（PROTOCOL_VERSION）。持たないサーバーは 0
    uint16_t    internalVersion;  ///< サーバー同士の版（INTERNAL_VERSION）。マッチメイカーとつながないサーバーは 0
    uint32_t    buildHash;        ///< 決定論の印（ゲームサーバーの [DetTest]）。シムを持たないサーバーは 0
    char        build[24];        ///< ビルドした日時（__DATE__ " " __TIME__）。終わりの 0 は無くてもよい
};

/// @brief どのサーバーも送るプロセスの数字
struct AdminProc
{
    uint64_t cpuUs;      ///< 起動してからの CPU 時間の合計（利用者＋OS、マイクロ秒）
    uint64_t rssBytes;   ///< 使っている実メモリ（Linux は RSS、Windows はワーキングセット）
};

/// @brief ゲームサーバーの毎秒の数字（[STAT] と同じ値に、処理時間の最大と予算超えの回数を足した物）
struct AdminGameMetrics
{
    AdminProc proc;
    float    loopHz;
    float    workAvgMs;     ///< 1回のループの処理時間（眠る時間を除く）の平均
    float    workMaxMs;     ///< 同じく最大
    uint16_t overBudget;    ///< 処理時間が 1 tick（16.7ms）を超えたループの数
    uint16_t sessions;      ///< 動いている試合
    uint16_t pending;       ///< 予約中（全員そろう前）
    uint16_t players;       ///< 試合中の人数
    uint8_t  accepting;     ///< 1 = 新しい予約を受ける（0 は青緑の入れ替えで受付停止中）
    float    inKBps, outKBps;
    float    inPktps, outPktps;
    uint32_t starve;        ///< 入力を推測した回数（全部の試合・全員の合計）
    uint32_t hold;          ///< 入力を待った回数（同じく）
};

/// @brief ロビーの毎秒の数字
struct AdminLobbyMetrics
{
    static constexpr int MODES = 3;          ///< GameMode の数
    static constexpr int REASONS = 4;        ///< REJECT_* の数（版・モード・置けない・受付停止）
    static constexpr int MAX_WAITS = 16;     ///< 1秒に載せる待ち時間の数の上限（超えた分は数だけ）

    AdminProc proc;
    float    loopHz;
    uint16_t clients;                ///< つないでいる人
    uint8_t  mmConnected;            ///< マッチメイカーにつながっているか
    uint16_t queued[MODES];          ///< モードごとの並んでいる人
    uint16_t matched;                ///< この1秒に組めた人
    uint16_t rejected[REASONS];      ///< この1秒に断った人（理由ごと）
    uint8_t  waitCount;              ///< 下の waitMs に入れた数
    uint32_t waitMs[MAX_WAITS];      ///< この1秒に組めた人の、並んでから組めるまでの時間
};

/// @brief マッチメイカーの毎秒の数字（[MMSTAT] と同じ値）
struct AdminMatchMetrics
{
    AdminProc proc;
    float    loopHz;
    uint16_t lobbies;       ///< つないでいるロビー
    uint16_t servers;       ///< 登録しているゲームサーバー
    uint16_t tickets;       ///< 持っている券
    uint16_t waiting;       ///< 組む相手を待っている券
    uint16_t placing;       ///< ゲームサーバーに置いている途中の試合
    uint16_t matches;       ///< この1秒に組めた試合
    uint16_t failed;        ///< この1秒に置けなかった試合
    uint8_t  maintenance;   ///< 1 = 受付停止中（maintenance.flag）
};

/// @brief 中継（STUN と 443 番の WebSocket）の毎秒の数字
struct AdminRelayMetrics
{
    AdminProc proc;
    uint16_t sessions;      ///< 中継中の WebSocket
    uint16_t maxSessions;   ///< その上限
    uint32_t msgsUp, msgsDown;     ///< この1秒のメッセージの数（上り＝クライアント → サーバー）
    uint32_t bytesUp, bytesDown;   ///< この1秒のバイト数
    uint32_t dropped;       ///< この1秒に上限で捨てたメッセージ
    uint32_t rejected;      ///< この1秒に断った接続（429・503）
    uint32_t stunBindings;  ///< この1秒に答えた STUN の問い合わせ
};

/// @brief 出来事の頭。後ろに文（UTF-8、ADMIN_EVENT_MAX_TEXT バイトまで、終わりの 0 なし）が続く
struct AdminEventHead
{
    int64_t ts;         ///< 起きた時刻（UNIX ミリ秒。つながっていない間に溜めた物も、起きた時刻のまま）
    uint8_t level;      ///< 0 情報・1 注意・2 警告
    char    code[24];   ///< 種類（英小文字・数字・_）。終わりの 0 は無くてもよい
};

// ---- 試合（版2、ゲームサーバーだけが送る）----

/// @brief 試合のメッセージの席の数（MAX_PLAYERS と同じ。このヘッダーはゲームの定義を読まないので別に持つ）
static constexpr int ADMIN_SEATS = 4;
/// @brief 交戦の2人組の数（4人なら 6 組）
static constexpr int ADMIN_PAIRS = 6;
/// @brief 巻き戻しの量の分かれ方の区切りの数（1 tick ずつ、最後の区切りは 15 tick 以上）
static constexpr int ADMIN_REWIND_BUCKETS = 16;

/// @brief AdminSeatLive::state
static constexpr uint8_t SEAT_PLAYING = 0;
static constexpr uint8_t SEAT_DROPPED = 1;    ///< 切れていて、猶予の間
static constexpr uint8_t SEAT_OUT = 2;        ///< 猶予が切れて、試合から外れた
static constexpr uint8_t SEAT_LEFT = 3;       ///< 自分で抜けた（戻れない。毎ラウンド倒れた扱い、版7）

/// @brief AdminSeatLive::flags・AdminSeatSummary::flags の印
static constexpr uint8_t SEAT_BOT = 1;        ///< ClientStats にボットの印（申告）
static constexpr uint8_t SEAT_RELAY = 2;      ///< ClientStats に中継の印（申告）
static constexpr uint8_t SEAT_LOOPBACK = 4;   ///< 送り元が 127.0.0.1（EC2 では中継を通っている。手元ではいつも立つ）
static constexpr uint8_t SEAT_STATS = 8;      ///< ClientStats が届いている（c で始まる値がある）

/// @brief 試合の様子の、1人分（毎秒の値）
struct AdminSeatLive
{
    uint8_t  state;          ///< SEAT_PLAYING・SEAT_DROPPED・SEAT_OUT
    uint8_t  team;
    uint8_t  flags;          ///< SEAT_BOT など
    uint8_t  alive;          ///< このラウンドで倒れていない
    uint16_t rttMs;          ///< ENet の往復時間（サーバーが測った）
    uint16_t rttVarMs;       ///< ENet の往復時間のばらつき
    uint8_t  upLossPct;      ///< 上りのパケットのロス（サーバーが数えた。GameState に載せている値）
    uint8_t  atdMs;          ///< その人への ATD の遅延（0〜50）
    uint8_t  queue;          ///< 入力のキューの長さ（tick）
    uint8_t  pad;
    uint16_t starve;         ///< この1秒に入力を推測した回数
    uint16_t hold;           ///< この1秒に入力を待った回数
    uint16_t kills, deaths;
    uint16_t cRttMs;         ///< ここからはクライアントの申告（ClientStats、SEAT_STATS のときだけ）
    uint16_t cInLoss10;      ///< 下りのロス（0.1%）
    uint16_t cJitter10;      ///< 試合の状態の届き方の揺れ（0.1ms）
    uint16_t cFps10;         ///< FPS（0.1。ボットは 0）
    uint16_t cTickRate10;    ///< Server Tick Rate（0.1）
};

// ---- 検知（版3、ゲームサーバーだけが送る。M4）----

/// @brief 検知の種類の数（ゲームサーバーの Detect::Kind。番号は管理ページとの取り決めで、後ろに足すだけ。空きを1つ持つ）
static constexpr int ADMIN_DETECT_KINDS = 8;

/// @brief AdminDetectRules::mode（GameServer の --detect）
static constexpr uint8_t DETECT_OFF = 0;       ///< 数えていない（版2のサーバーも 0 になる）
static constexpr uint8_t DETECT_RECORD = 1;    ///< 数えるだけ
static constexpr uint8_t DETECT_ENFORCE = 2;   ///< 外す

/// @brief 検知のモードと外す線（試合の様子と要約の後ろに付ける）。線は誤検知を測って変える（M4d）ので、
///        ランクサーバーは決め打ちせず、届いた値で「線までの近さ」を出す
struct AdminDetectRules
{
    uint8_t  mode;               ///< DETECT_OFF など
    uint8_t  speedStrikeLimit;   ///< 速い窓がこの数だけ続いたら外す線
    uint16_t speedLimit1000;     ///< これより速い窓を数える（1000 = 1倍）
    uint8_t  oldViewLimit;       ///< 窓の中の古い申告がこの数になったら外す線
    uint8_t  pad;
    uint16_t oldViewWindowS;     ///< 古い申告を数える窓（秒）
};

/// @brief 1人分の検知の記録（試合の始めから）
struct AdminSeatDetect
{
    uint16_t counts[ADMIN_DETECT_KINDS];   ///< 種類ごとの回数（65535 で頭打ち）
    uint16_t speedLast1000;     ///< いちばん新しい窓の速さ（1000 = 1倍。0 はまだ比べていない）
    uint16_t speedMax1000;      ///< いちばん速かった窓
    uint8_t  speedStrikes;      ///< 続けて速かった窓の数
    uint8_t  oldViewInWindow;   ///< 今の窓の中の古い申告の回数（要約では 0）
    uint8_t  oldViewMax;        ///< 窓の中の回数の最大
    uint8_t  line;              ///< 外す線を越えた種類 + 1（0 は越えていない）
};

/// @brief AdminMatchLive::phase
static constexpr uint8_t MATCH_ROUND = 0;
static constexpr uint8_t MATCH_INTERVAL = 1;  ///< ラウンドの合間
static constexpr uint8_t MATCH_PAUSED = 2;    ///< 切断で止めている

/// @brief 試合の様子（試合ごとに毎秒）
struct AdminMatchLive
{
    uint64_t sessionId;       ///< マッチメイカーが決めたセッション（64bit）
    int64_t  startedMs;       ///< 試合が始まった時刻（UNIX ミリ秒）
    uint8_t  mode;            ///< GameMode
    uint8_t  seats;           ///< 人数（seat の前からこの数だけ使う）
    uint8_t  phase;           ///< MATCH_ROUND など
    uint8_t  round;           ///< 今のラウンド（1 から）
    uint8_t  teamRounds[ADMIN_SEATS];   ///< チームごとの獲得ラウンド
    uint16_t roundRemainS;    ///< ラウンドの残り（秒）
    char     map[16];         ///< マップの名前（ASCII。終わりの 0 は無くてもよい）
    AdminSeatLive seat[ADMIN_SEATS];
    // ---- ここから版3（M4）。版2のサーバーは送らないので、ランクサーバーは 0 のまま読む ----
    AdminDetectRules detectRules;           ///< 検知のモードと外す線
    AdminSeatDetect  detect[ADMIN_SEATS];   ///< 席ごとの検知の記録
};

/// @brief AdminSeatSummary::outcome
static constexpr uint8_t OUTCOME_PLAYED = 0;   ///< 最後までいた
static constexpr uint8_t OUTCOME_DROPPED = 1;  ///< 切れたまま試合が終わった
static constexpr uint8_t OUTCOME_OUT = 2;      ///< 猶予が切れて外れた
static constexpr uint8_t OUTCOME_KICKED = 3;   ///< 検知で外した（M4e）
static constexpr uint8_t OUTCOME_LEFT = 4;     ///< 自分で抜けた（版7）

/// @brief 試合の要約の、1人分。平均は試合中の毎秒の値から
struct AdminSeatSummary
{
    uint8_t  team, flags, outcome, pad;
    uint16_t kills, deaths;
    uint16_t drops, reconnects, migrations;
    uint16_t stallMaxMs;      ///< 引っ越しで止まっていた長さの最大（65535 で頭打ち）
    uint16_t rttAvgMs, rttMaxMs;   ///< サーバーが測った往復時間の平均と最大
    uint16_t upLossAvg10;     ///< 上りのロスの平均（0.1%）
    uint16_t cInLossAvg10;    ///< ここから 4 つはクライアントの申告の平均（届いた秒だけ）。届かなければ 0
    uint16_t cJitterAvg10;
    uint16_t cFpsAvg10, cFpsMin10;
    uint16_t statSeconds;     ///< 申告が届いた秒の数
    uint16_t downAvgMs;       ///< 下りの片道（ATD の前）の平均（[ATDSTAT] と同じ）
    uint16_t atdAvgMs;        ///< 交戦中の ATD の遅延の平均
    uint32_t engagedTicks;    ///< 誰かと交戦していた tick
    uint32_t shots, declared, clamped;   ///< 判定した射撃・申告の tick まで戻した数・申告を引き戻した数（ViewStats）
    int16_t  viewDiff100;     ///< 申告 − 推定 の巻き戻しの平均（0.01 tick）
    uint16_t viewAbs100;      ///< |申告 − 推定| の平均（0.01 tick）
    uint16_t rewind[ADMIN_REWIND_BUCKETS];   ///< 判定した射撃の巻き戻しの量の分かれ方（65535 で頭打ち）
    uint32_t guesses, holds;  ///< 入力を推測した・待った tick
    uint32_t judged, moveMiss, fireMiss, aimMiss;   ///< 推測の採点（[GameSession] の行と同じ）
    uint16_t aimErr100;       ///< 推測した向きの誤差の平均（0.01 度）
    uint16_t pad2;
};

/// @brief 交戦した2人組の記録（[ATDSTAT] pair と同じ）
struct AdminAtdPair
{
    uint8_t  a, b;            ///< 席（a < b）
    uint16_t rawDiff10;       ///< 交戦中の、ATD の前の下りの遅延の差の平均（0.1ms）
    uint16_t effDiff10;       ///< 同じく ATD の後（0.1ms）。小さいほど条件がそろっている
    uint32_t ticks;           ///< 交戦していた tick
};

/// @brief AdminMatchSummary::endReason
static constexpr uint8_t END_SCORE = 0;     ///< 先取かラウンドの上限で決着
static constexpr uint8_t END_GRACE = 1;     ///< 切断の猶予が切れた
static constexpr uint8_t END_OUT = 2;       ///< 外れた人が出て、残りが1チームになった
static constexpr uint8_t END_CLOSED = 3;    ///< 結果を出さずに閉じた（全員いなくなった）
static constexpr uint8_t END_VOID = 4;      ///< ありえない入力（段1）で外したので、試合ごと終えた（勝ちなし、B2d-1）
/// @brief AdminMatchSummary::winnerTeam：勝ちが決まらずに閉じた（0xFF は引き分け＝MATCH_DRAW）
static constexpr uint8_t WINNER_NONE = 0xFE;

/// @brief AdminSeatResult::goneRound：試合の終わりまでいた
static constexpr uint8_t GONE_NEVER = 0xFF;

/// @brief 1人分の成績（版6、B2d-1）。ランクの計算と戦績に使う
struct AdminSeatResult
{
    uint16_t damage;          ///< 与えたダメージ（倒した後の余りは入れない）
    uint16_t hits, headHits;  ///< 当てた弾・そのうち頭
    uint16_t fired;           ///< 撃った弾
    uint16_t assists;         ///< 自分が削った敵を、同じラウンドに味方が倒した（4人戦は味方がいないので 0）
    uint8_t  firstKills;      ///< ラウンドの最初のキル
    uint8_t  roundsIn;        ///< ラウンドの終わりに試合にいた数（成績をラウンドで割るときの数）
    uint8_t  roundsSurvived;  ///< そのうち生き残っていた数
    uint8_t  goneLead;        ///< 最後に抜けた・切れた・外れたときの、いちばん多いチームの得点
    uint8_t  goneRound;       ///< そのときの消化したラウンド（GONE_NEVER は最後までいた）
    uint8_t  pad;
};

/// @brief 試合の要約（試合の終わりに1回）。ランクの R5 の試合結果に広げられる形（同じセッション・席・成績）
struct AdminMatchSummary
{
    uint64_t sessionId;
    int64_t  startedMs, endedMs;
    uint8_t  mode, seats, endReason, winnerTeam;
    uint8_t  rounds;          ///< 消化したラウンド（引き分けも含む）
    uint8_t  atdOn;           ///< ATD を掛けていたか（--atd=off の計測で 0）
    uint8_t  pairCount;       ///< pairs の前からこの数だけ使う
    uint8_t  pad;
    uint8_t  teamRounds[ADMIN_SEATS];
    char     map[16];
    AdminSeatSummary seat[ADMIN_SEATS];
    AdminAtdPair pairs[ADMIN_PAIRS];
    // ---- ここから版3（M4）。版2のサーバーは送らないので、ランクサーバーは 0 のまま読む ----
    AdminDetectRules detectRules;           ///< 検知のモードと外す線
    AdminSeatDetect  detect[ADMIN_SEATS];   ///< 席ごとの、試合の終わりの検知の記録
    // ---- ここから版6（B2d-1）。版5までのサーバーは送らない ----
    AdminSeatResult  result[ADMIN_SEATS];   ///< 席ごとの成績
    // ---- ここから版7（R2）。版6までのサーバーは送らない ----
    uint32_t replayBytes;                   ///< リプレイの大きさ（0 は書いていない・書けなかった）
    uint8_t  replaySha256[32];              ///< リプレイの中身の SHA-256（ランクサーバーが置き場所のファイルと突き合わせる）
};

/// @brief AdminConnEvent::kind
static constexpr uint8_t CONN_DROP = 1;      ///< 切れた（猶予が始まった）
static constexpr uint8_t CONN_BACK = 2;      ///< A2 で戻った
static constexpr uint8_t CONN_OUT = 3;       ///< 猶予が切れて外れた
static constexpr uint8_t CONN_MIGRATE = 4;   ///< 引っ越し（N3）で住所が変わった
/// @brief AdminConnEvent::flags の印
static constexpr uint8_t CONN_PAUSED = 1;      ///< 切断で試合を止めた（1対1・2対2 で片方のチームが全員いない）
static constexpr uint8_t CONN_IP_CHANGED = 2;  ///< 引っ越しで IP も変わった（ポートだけでなく）
static constexpr uint8_t CONN_RELAY = 4;       ///< その席は中継の印を申告している
static constexpr uint8_t CONN_QUICK = 8;       ///< BACK：サーバーが切断に気づく前に戻った（古い接続を差し替えた。長さは古い接続から最後に届いてから）
static constexpr uint8_t CONN_KICKED = 16;     ///< OUT：猶予切れではなく、検知で外した（M4e）
static constexpr uint8_t CONN_LEFT = 32;       ///< OUT：本人が自分で抜けた（メニュー、または切れた後に「戻らない」。版7）
static constexpr uint8_t CONN_UNTIL_END = 64;  ///< DROP：試合を止めず、席を試合の終わりまで空けておく（2対2・4人戦。版7）

/// @brief つながりの出来事1件。プレイヤーの IP は載せない
struct AdminConnEvent
{
    int64_t  ts;
    uint64_t sessionId;
    uint8_t  seat, kind, flags, pad;
    uint32_t valueMs;   ///< DROP は猶予・BACK は切れていた長さ・MIGRATE は止まっていた長さ（最後に届いてから）・OUT は 0
};

/// @brief AdminDetection::flags の印
static constexpr uint8_t DETECT_LINE = 1;     ///< この回で外す線を越えた
static constexpr uint8_t DETECT_KICKED = 2;   ///< 外した（M4e の enforce から）

/// @brief 検知の中身の文の長さ（バイト）
static constexpr size_t ADMIN_DETECT_DETAIL = 96;

/// @brief 検知1件。種類ごとに最初の数回（ログに出すのと同じ）と、外す線を越えたときに送る。プレイヤーの IP は載せない
struct AdminDetection
{
    int64_t  ts;
    uint64_t sessionId;
    uint8_t  seat;
    uint8_t  kind;          ///< 種類（AdminDetectKind の番号）
    uint8_t  stage;         ///< 1 ありえない・2 疑わしい・3 数えるだけ
    uint8_t  flags;         ///< DETECT_LINE など
    uint8_t  seatFlags;     ///< その時の SEAT_BOT など
    uint8_t  mode;          ///< DETECT_RECORD など
    uint16_t pad;
    uint32_t count;         ///< この試合でのこの種類の回数（この回を含む）
    char     detail[ADMIN_DETECT_DETAIL];   ///< 中身（ASCII。終わりの 0 は無くてもよい）
};

// ---- 通信量（版4、A1、ゲームサーバーだけが送る）----

/// @brief 通信量の種類の数。1〜29 はゲームのパケットの種類（PacketType）と同じ番号、0 は知らない種類
static constexpr int ADMIN_TRAFFIC_KINDS = 32;
static constexpr uint8_t TRAFFIC_HANDSHAKE = 30;   ///< 暗号化の握手（平文の ENet パケット。つないだときに1往復）
static constexpr uint8_t TRAFFIC_MIGRATE = 31;     ///< 引っ越し（ENet の外の UDP。申し出と答えが上り、問いが下り）

/// @brief 1つの種類・向きの、回数と中身の合計（暗号化の前のバイト。握手と引っ越しはそのままの大きさ）
struct AdminTrafficCell
{
    uint32_t count;
    uint32_t bytes;
};

/// @brief 1人分の通信量。試合の終わりに、席ごとに1つずつ送る（4人分を1つにすると 1024B を超える）
struct AdminSeatTraffic
{
    uint64_t sessionId;
    uint8_t  seat;
    uint8_t  pad[3];
    uint32_t udpInDatagrams;   ///< 届いた UDP の数（実際の数。ENet の確認の返事や ping も入る）
    uint32_t udpInBytes;       ///< 届いた UDP の中身の合計（ENet の頭を含む。IP と UDP の頭は入らない）
    AdminTrafficCell up[ADMIN_TRAFFIC_KINDS];     ///< クライアント → サーバー
    AdminTrafficCell down[ADMIN_TRAFFIC_KINDS];   ///< サーバー → クライアント
};

// ---- 組んだ知らせ（版5、マッチメイカーだけが送る。B2c）----
/// @brief AdminLineupSeat::flags
static constexpr uint8_t LINEUP_TEST = 1;   ///< 試験用アカウント（参加券の TICKET_TEST）

/// @brief 組んだ試合の1席分
struct AdminLineupSeat
{
    int64_t accountId;   ///< 参加券のアカウント。ゲストは 0
    uint8_t team;
    uint8_t flags;       ///< LINEUP_TEST
    uint8_t pad[6];
};

/// @brief 組んだ知らせ。ゲームサーバーが予約を受けたときに送る。ランクサーバーは試合中の印とシーズンを決める
struct AdminMatchCreated
{
    uint64_t sessionId;
    uint16_t port;        ///< 置いたゲームサーバーのポート（試合の要約の port と同じ）
    uint8_t  mode;        ///< GameMode
    uint8_t  seats;       ///< 人数（seat の前からこの数だけ使う）
    uint8_t  pad[4];
    int64_t  createdMs;   ///< 組めた時刻（UNIX ミリ秒）
    AdminLineupSeat seat[ADMIN_SEATS];
};

/// @brief 終わりの知らせ。ゲームサーバーの SessionClosed を受けたときに送る
struct AdminMatchClosed
{
    uint64_t sessionId;
    uint16_t port;
    uint8_t  how;         ///< 0 決着した（猶予切れも含む）・1 そろわないまま予約が切れた（ServiceMessages.h の CLOSED_* と同じ値）
    uint8_t  pad[5];
    int64_t  closedMs;
};

/// @brief 返事。どの知らせを書き終えたか（種類・セッション・ポートで見分ける）
struct AdminAck
{
    uint8_t  type;        ///< AdminType::MatchCreated か MatchClosed。ゲームサーバーへは MatchSummary（版6）
    uint8_t  pad;
    uint16_t port;
    uint8_t  pad2[4];
    uint64_t sessionId;
};

#pragma pack(pop)

/// @brief 版2のサーバーが送る、試合の様子と要約の大きさ（版3で後ろに足した検知の分が無い）
static constexpr size_t ADMIN_MATCH_LIVE_V2 = offsetof(AdminMatchLive, detectRules);
static constexpr size_t ADMIN_MATCH_SUMMARY_V2 = offsetof(AdminMatchSummary, detectRules);
/// @brief 版3〜5のサーバーが送る、試合の要約の大きさ（版6で後ろに足した成績の分が無い）
static constexpr size_t ADMIN_MATCH_SUMMARY_V5 = offsetof(AdminMatchSummary, result);
/// @brief 版6のサーバーが送る、試合の要約の大きさ（版7で後ろに足したリプレイの分が無い）
static constexpr size_t ADMIN_MATCH_SUMMARY_V6 = offsetof(AdminMatchSummary, replayBytes);

/// @brief 検知の種類の名前と段（1 ありえない・2 疑わしい・3 数えるだけ）
struct AdminDetectKindInfo
{
    const char* name;
    uint8_t     stage;
};

/// @brief 番号から、検知の種類の名前と段。ゲームサーバーの Detect::Info と同じ並び（DetectorTests で突き合わせる）。
///        知らない番号は "unknown"（段 0）
inline AdminDetectKindInfo AdminDetectKind(int kind)
{
    static const AdminDetectKindInfo KINDS[] = {
        { "pitch", 1 }, { "buttons", 1 }, { "buffer", 1 }, { "view_ahead", 1 },
        { "speed", 2 }, { "old_view", 2 }, { "stuffing", 3 },
    };
    if (kind < 0 || kind >= (int)(sizeof(KINDS) / sizeof(KINDS[0]))) return { "unknown", 0 };
    return KINDS[kind];
}

/// @brief kind ごとの Metrics の大きさ。知らない kind は 0
inline size_t AdminMetricsSize(ServiceKind kind)
{
    switch (kind)
    {
    case ServiceKind::GameServer: return sizeof(AdminGameMetrics);
    case ServiceKind::Lobby:      return sizeof(AdminLobbyMetrics);
    case ServiceKind::MatchMaker: return sizeof(AdminMatchMetrics);
    case ServiceKind::Relay:      return sizeof(AdminRelayMetrics);
    }
    return 0;
}
