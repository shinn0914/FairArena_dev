#pragma once
#include <cstddef>
#include <cstdint>

/**
 * @file AdminMessages.h
 * @brief 各サーバー → ランクサーバー（127.0.0.1:7791）の取り決め。管理ページの数字を集める（管理と検知の段 M2）。
 *        TcpLink.h の区切り（長さ＋種類＋中身）に載せて送る。クライアントは使わない。
 *
 *        つないだら最初に AdminHello を1回、その後は毎秒 Metrics と、起きたときの Event、停止の合図で終わるときに Bye を送る。
 *        ランクサーバーからは何も返さない（版が違えば切るだけ）。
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
static constexpr uint16_t ADMIN_LINK_VERSION = 1;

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

#pragma pack(pop)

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
