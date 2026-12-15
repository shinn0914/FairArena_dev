/**
 * @file LoadTestClient.cpp
 * @brief サーバー負荷試験用のヘッドレスクライアント。
 *        1プロセスで N 人分の仮想プレイヤーを動かし、
 *        マッチングのみ（--mode=match）または対戦まで（--mode=game）を再現する。
 *
 * 使い方:
 *   ./LoadTestClient --host=35.75.139.198 --count=50 --mode=match
 *   ./LoadTestClient --host=35.75.139.198 --count=20 --mode=game --duration=30
 *
 * オプション:
 *   --host=IP           接続先（既定 127.0.0.1）
 *   --count=N           仮想クライアント数（既定 10）
 *   --mode=match|game   match=マッチング成立まで / game=対戦まで（既定 match）
 *   --rate=R            投入レート(人/秒)。0 なら全員同時投入（既定 0）
 *   --duration=S        試験の上限時間(秒)（既定 30）
 *   --game-mode=duel|team|ffa  並ぶモード（既定 duel）。2対2と4人戦はサーバーが開けている間だけ
 *   --fight             全員がデモの相手と同じ動き（いちばん近い敵を狙って撃つ）。ルールの試験用。
 *                       --mode=game を兼ねる。遮蔽の無いマップ（GameServer --allow-dev --map=0）と組む
 *   --demo              展示の相手役。試合が終わると並び直し、いつまでも続ける。人数は既定で1。
 *                       2対2・4人戦には --game-mode と --count=3 を付けて、人が1人入れば始まるようにする（step4d）
 *                       試合の途中で切れたら、クライアントと同じく席の鍵で同じ試合へ戻りに行く（A2）。
 *                       猶予のうちに戻れなければ並び直す
 *   --netsim-down=MS    試合が始まるたびに、自分の下りを MS だけ遅らせてもらう（ATD の計測用。
 *                       GameServer の --allow-dev が要る、step6）
 *   --force-relay       443番の中継（WebSocket）を通す（N2b、Windows だけ）。全員で1本の WebSocket を使うので、
 *                       中継の1本あたりの平均の上限（毎秒 200 件、Relay::RATE_MSGS_PER_SEC）に収まる --count=1〜3 で使う。127.x なら手元の RelayServer へ直接
 *   --proxy=HOST:PORT   中継の WebSocket をこのプロキシだけに通す（tools/test_proxy.ps1 と組む）。無ければ Windows の設定
 *   --rebind-at=S       試合が始まって S 秒たったら、ゲームサーバーとの UDP の口を作り直す（1試合に1回。N3 の引っ越しの試験。
 *                       NAT の外向きのポートが変わったまね）。引っ越しの結果は [MIGRATE] の行と、最後の集計に出る
 *   --netsim=DL,DJ,DP,UL,UJ,UP  試合が始まるたびに、自分の回線を悪くしてもらう（下りの遅延 ms・揺れ ms・ロス %、
 *                       上りの遅延 ms・揺れ ms・ロス %。後ろは省ける）。検知の誤検知の計測用（M4d。GameServer の --allow-dev が要る）
 *   --cheat=LIST        改造したクライアントのまね（M4d、検知の試験）。カンマ区切りで pitch・buttons・buffer
 *                       （10秒に1回ありえない値）、speed（シムを速く回す）、old-view・view-ahead（古い・届く前の tick を
 *                       見ていたと申告）。Debug ビルドで、手元のサーバー（127.x）相手のときだけ効く
 *   --cheat-speed=R     speed のときの速さ（既定 1.1 倍）
 *   --honest-view       クライアントと同じく「見ていた tick」を申告する（届いたいちばん新しい GameState の tick）。
 *                       申告の無いボットは古い申告の検知に掛からないので、正直な人の試験に使う
 *   --stall=MS,S        試合が始まって S 秒ごとに、MS の間だけ届いた GameState を使わない（下りが止まったまね）。
 *                       その間の申告は最後に届いた tick のまま（クライアントと同じ）。--honest-view と組む
 *   --leave-at=S        試合が始まって S 秒たったら、自分で試合から抜ける（LeaveMatch。版7の試験。--demo なら並び直す）
 *   --resume-leave      試合の途中で切れたら、戻らずに抜ける（JoinSession の leave。版7の試験。--demo と一緒に使う）
 */
#include <enet/enet.h>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>

#include "Net/MatchPackets.h"
#include "Net/Packets.h"
#include "Net/SecureEnet.h"   // ロビーとゲームサーバーとの暗号化（S）
#include "Net/MigrateEnet.h"  // 外向きの住所が変わったときの引っ越し（N3）
#include "Net/ClientStats.h"  // 1秒ごとの回線の数字（版6）
#include "Net/SignKeys.h"
#include "Sim/MoveSim.h"   // BTN_SHOOT などの入力ビット定義
#include "Sim/Hitbox.h"    // 壁越しかどうかの判定（サーバーの遮蔽と同じ箱とレイ）
#include "Net/RelayBridge.h"   // 443番の中継（N2b、Windows だけ）

static constexpr uint16_t MATCH_PORT = 7778;
static constexpr double   TICK_MS = 1000.0 / 60.0;

/// デモの相手の強さの調整。どちらの値も、大きくするほどボットが弱くなる。
/// 弱めから始める。一度も当てられない来場者は、そのまま立ち去ってしまう。
/// 狙いのずれの行き先の幅（ラジアン）。ずれは行き先へ少しずつ寄せるので、途中は中ほどに寄る。
/// 毎 tick 引き直していたときの 0.10 と同じばらつきになるよう、0.12 にしている
static constexpr double   BOT_AIM_ERROR = 0.12;
static constexpr uint32_t BOT_AIM_DRIFT_TICKS = 20;   ///< 狙いのずれの行き先を引き直すまでの tick 数
static constexpr double   BOT_AIM_FOLLOW = 0.15;      ///< 1 tick で行き先へ寄せる割合（20 tick で 96%）
static constexpr uint32_t BOT_STRAFE_TICKS = 40;     ///< 横移動の向きを変えるまでの tick 数
/// 次に撃つまでの tick 数。1発のダメージを 10 から 25 に上げたので（版8）、止まった相手を倒すまでの時間が
/// 前と同じになるよう 24 から延ばした
static constexpr uint32_t BOT_FIRE_TICKS = 72;
/// 撃つ前に足を止める tick 数。走りながらだと弾がばらつくので（版8）、まっすぐ撃てる速さまで落ちる 9 tick より長くする
static constexpr uint32_t BOT_STOP_TICKS = 11;
static constexpr double   DEMO_REQUEUE_MS = 2000.0; ///< 並び直す前に待つ時間
/// 試合の途中で切れたとき、つながらなければつなぎ直す間隔と、サーバーの猶予より長く粘る分。
/// どちらもクライアントの RECONNECT_INTERVAL・RECONNECT_MARGIN と同じ（試合が終わったと決めるのはサーバー）
static constexpr double   DEMO_RESUME_RETRY_MS = 3000.0;
static constexpr double   DEMO_RESUME_MARGIN_MS = 5000.0;
static constexpr double   DEMO_RESUME_CAP_MS = 3600000.0;   ///< 席が試合の終わりまで空いているとき（版7）に、戻りに行き続ける上限
/// 壁の向こうの敵へ回り込むとき、同じ向きへ横に動き続ける tick 数。抜けられなければ向きを変える
/// （外壁の角などで、片側へは回れないことがある）
static constexpr uint32_t BOT_DETOUR_TICKS = 150;

using clk = std::chrono::steady_clock;
static clk::time_point g_t0;

/// @brief 試験開始からの経過ミリ秒。
static double NowMs()
{
    return std::chrono::duration<double, std::milli>(clk::now() - g_t0).count();
}

enum class Mode { Match, Game };

/// @brief 仮想プレイヤーの進行状態。
enum class St { Idle, MMConnecting, Queued, Matched, GameConnecting, InGame, Resuming, Failed };

/**
 * @struct NetMeter
 * @brief ボットの回線の数字（版6の ClientStats に載せる）。クライアントの NetworkManager と同じ数え方を小さくしたもの：
 *        下りのロスは連番の抜け（60個ごと）、揺れは RFC 3550 の式、Server Tick Rate は続けて届いた間に進んだ tick。
 */
struct NetMeter
{
    bool     valid = false;
    uint32_t lastSeq = 0, lastTick = 0;
    double   lastRecvMs = 0.0;
    int      recv = 0, lost = 0;
    double   lossPct = 0.0, jitterMs = 0.0, tickRate = 0.0;
    uint32_t tickSum = 0;
    double   tickTimeMs = 0.0;

    /// @brief 試合の状態が届いたとき
    void OnState(uint32_t seq, uint32_t serverTick, double now)
    {
        if (valid && serverTick > lastTick)
        {
            const double gap = now - lastRecvMs;
            if (gap <= 250.0)   // 合間と猶予の後の1つ目は数えない（クライアントの JITTER_GAP_MS と同じ）
            {
                const double d = gap - (double)(serverTick - lastTick) * (1000.0 / 60.0);
                jitterMs += (std::fabs(d) - jitterMs) / 16.0;
                tickSum += serverTick - lastTick;
                tickTimeMs += gap;
                if (tickTimeMs >= 1000.0) { tickRate = tickSum * 1000.0 / tickTimeMs; tickSum = 0; tickTimeMs = 0.0; }
            }
        }
        if (!valid || serverTick > lastTick) { lastTick = serverTick; lastRecvMs = now; }

        if (!valid) recv++;
        else if (seq > lastSeq) { lost += (int)(seq - lastSeq - 1); recv++; }
        if (!valid || seq > lastSeq) lastSeq = seq;
        if (recv + lost >= 60) { lossPct = 100.0 * lost / (recv + lost); recv = 0; lost = 0; }
        valid = true;
    }
};

/// @brief 仮想プレイヤー1人分。実クライアントの通信手順だけを再現する。
struct Bot
{
    int       id = 0;
    St        state = St::Idle;
    ENetPeer* mmPeer = nullptr;
    ENetPeer* gamePeer = nullptr;
    double    tSpawn = 0.0;   ///< enet_host_connect を発行した時刻
    double    tJoin = 0.0;    ///< JoinQueue 送信時刻
    double    tMatch = 0.0;   ///< MatchFound 受信時刻
    double    tInGame = 0.0;  ///< GameServer 接続完了時刻
    uint32_t  tick = 0;
    uint32_t  gsRecv = 0;     ///< 受信した GameState 数
    uint8_t   histBtn[3]{};
    uint16_t  histYaw[3]{};
    uint16_t  histPitch[3]{};
    uint32_t  histView[3]{};      ///< 申告する「見ていた tick」（1/256 tick。0 は申告なし。改造のまねのときだけ使う、M4d）
    uint32_t  lastServerTick = 0; ///< 届いたいちばん新しい GameState の tick
    uint32_t  rng = 1;        ///< 入力生成用の xorshift 状態
    uint64_t sessionID = 0;   ///< MatchFound で受け取ったセッション（64bit）
    uint8_t  token[SESSION_TOKEN_BYTES] = {};   ///< 同スロットの鍵
    ENetAddress gameAddr{};   ///< MatchFound で受け取ったゲームサーバーの住所
    uint8_t  slot = 0;          ///< 自分の席。GameStart で確定する
    GameMode matchMode = GameMode::Duel;   ///< 入った試合のモード。GameStart で確定する（チーム分けに使う）
    float    myX = 0, myY = 0, myZ = 0;
    float    oppX = 0, oppY = 0, oppZ = 0;   ///< 狙う相手（生きている敵のうち、いちばん近い人）
    bool     hasTarget = false;      ///< 狙える敵がいる（敵が全員倒れているなら false）
    int      myAmmo = 30;       ///< auth から読む自分の残弾
    bool     haveState = false;
    uint32_t fireCooldown = 0;
    uint32_t strafeTimer = 0;
    int      strafeDir = 1;
    double   aimErr = 0.0;      ///< いまの狙いのずれ（ラジアン）
    double   aimErrGoal = 0.0;  ///< 狙いのずれの行き先
    double   requeueAtMs = 0.0; ///< demo: 並び直す時刻。0 は予定なし
    std::vector<Hitbox::Box> walls;   ///< MapData で受け取った障害物（step4d）
    uint32_t blockedTicks = 0;        ///< 敵が壁の向こうにいる間の tick 数（回り込みの向きを変えるのに使う）
    SecureChannel mmChannel;          ///< ロビーとの暗号化（接続ごとに握手し直す）
    SecureChannel gameChannel;        ///< ゲームサーバーとの暗号化
    MigrateClient migrate;            ///< 外向きの住所が変わったときの引っ越し（N3）
    double   lastGsMs = 0.0;          ///< 最後に GameState が届いた時刻
    bool     watchGap = false;        ///< 引っ越しを始めた。GameState の止まりの長さを1回だけ出す
    bool     relayReopenAsked = false;   ///< 今の引っ越しで、もう中継の開き直しを頼んだ（A3。1つの止まりで1回）
    double   watchUntilMs = 0.0;      ///< 通信が戻ってから、止まりを数えるのをやめる時刻（0 は戻る前。ラウンドの合間を拾わない）
    NetMeter net;                     ///< サーバーへ送る回線の数字（版6）
    double   nextStatsMs = 0.0;       ///< 次に ClientStats を送る時刻（0 はまだ試合の状態が届いていない）
    bool     started = false;         ///< GameStart を受け取った（切れたら戻りに行く。その前なら並び直す）
    uint32_t graceMs = 0;             ///< サーバーが切れた席を空けておく時間（GameStart・ResumeSession）
    double   resumeStartMs = 0.0;     ///< 戻りに行き始めた時刻
    double   resumeNextMs = 0.0;      ///< 次につなぎに行く時刻
    bool     resumeLinked = false;    ///< 戻る途中の接続がつながった（握手と ResumeSession を待っている）
    double   leaveAtMs = 0.0;         ///< --leave-at：この時刻に自分で抜ける（0 は予定なし。版7の試験）
    double   stallAtMs = 0.0;         ///< --stall：次に下りを止め始める時刻（0 は止めない）
};

/// @brief 下りが止まったまね（--stall）。止めている間なら true（その間の GameState は届かなかったことにする）
static bool Stalled(Bot& b, double nowMs, double lenMs, double everyMs)
{
    if (lenMs <= 0.0 || b.stallAtMs <= 0.0 || nowMs < b.stallAtMs) return false;
    if (nowMs < b.stallAtMs + lenMs) return true;
    printf("[STALL] bot=%d 下りを %.0fms 止めました\n", b.id, lenMs);
    fflush(stdout);
    b.stallAtMs += everyMs;   // 明けた。次の止まり
    return false;
}

/// @brief ゲームサーバー用のホストは全員で1つなので、引っ越しの問いがどのボットあてかを探す
static std::vector<Bot>* g_bots = nullptr;

/// @brief ENet が読む前に、引っ越し（N3）の問いを抜き出して、あて先のボットが答える
static int ENET_CALLBACK GameIntercept(ENetHost* host, ENetEvent*)
{
    if (ClassifyMigrate(host->receivedData, host->receivedDataLength) != MigrateKind::Challenge) return 0;
    if (g_bots)
        for (Bot& b : *g_bots)
            if (b.gamePeer && b.migrate.AnswerChallenge(host, b.gamePeer)) break;
    return 1;   // 問いは ENet に渡さない
}

/// @brief 握手2の署名を確かめる。信じるのは本番の鍵と、127.0.0.1 のサーバーなら開発用の鍵
///        （trustDevKey は本当のサーバーの住所で決める。中継のときは、つなぐ先が手元の橋の 127.0.0.1 になるため）
static bool FinishHello(SecureChannel& ch, bool trustDevKey, const ENetPacket* p, const char* who)
{
    uint8_t trusted[MAX_TRUSTED_SIGN_KEYS][crypto_sign_PUBLICKEYBYTES];
    const size_t count = CollectTrustedSignKeys(trustDevKey, trusted, MAX_TRUSTED_SIGN_KEYS);
    const SecureChannel::HelloResult r = ch.FinishClient(p->data, p->dataLength, trusted, count);
    if (r == SecureChannel::HelloResult::Ok) return true;
    printf("[DEMO] %s の握手に失敗しました（%s）\n", who,
        r == SecureChannel::HelloResult::BadVersion ? "版違い" : "署名を確かめられない");
    fflush(stdout);
    return false;
}

/// @brief 使い捨ての鍵を作り、握手1を送る（接続したらすぐ）
static void SendHello(ENetPeer* peer, SecureChannel& ch)
{
    ClientHelloPacket hello{};
    if (ch.BeginClient(hello)) SendPlain(peer, &hello, sizeof(hello));
}

/// @brief ボットの目から狙う敵の胴の中心まで、壁に遮られていないか（step4d）。
///        サーバーの遮蔽の判定と同じ箱・同じ高さを使う。壁越しに撃っても当たらないので、
///        遮られている間は撃たずに回り込む
static bool LineOfSight(const Bot& b)
{
    const float ox = b.myX, oy = b.myY + SimConst::EYE_HEIGHT.ToFloat(), oz = b.myZ;
    float dx = b.oppX - ox, dy = b.oppY + Hitbox::COVER_AIM_HEIGHT - oy, dz = b.oppZ - oz;
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist < 1e-3f) return true;
    dx /= dist; dy /= dist; dz /= dist;
    for (const Hitbox::Box& w : b.walls)
        if (Hitbox::RayHitsBox(ox, oy, oz, dx, dy, dz, dist, w)) return false;
    return true;
}

/// @brief デモ：試合の途中で切れた。席の鍵で同じ試合へ戻りに行く（A2、クライアントと同じ）。
///        つなぎに行くのは下のループ。サーバーは JoinSession を見て、古い接続を差し替えて ResumeSession を返す
static void BeginResume(Bot& b, double now)
{
    if (b.gamePeer) { enet_peer_reset(b.gamePeer); b.gamePeer = nullptr; }   // サーバーへは知らせない（届かない）
    b.gameChannel.Reset();   // 鍵は接続ごと。つないだら握手し直す
    b.migrate.Reset();
    b.watchGap = false;
    b.state = St::Resuming;
    b.resumeStartMs = now;
    b.resumeNextMs = now;    // 1回目はすぐ
    b.resumeLinked = false;
    if (b.graceMs == GRACE_UNTIL_END)
        printf("[DEMO] bot=%d slot=%u 試合から切れました。戻りに行きます（席は試合の終わりまで空いている）\n", b.id, (unsigned)b.slot);
    else
        printf("[DEMO] bot=%d slot=%u 試合から切れました。戻りに行きます（猶予 %.0f 秒）\n",
            b.id, (unsigned)b.slot, b.graceMs / 1000.0);
    fflush(stdout);
}

/// @brief 昇順ソート済み配列からパーセンタイルを取る。
static double Pct(const std::vector<double>& v, double p)
{
    if (v.empty()) return 0.0;
    size_t i = (size_t)(p * (v.size() - 1));
    return v[i];
}

/// @brief 改造したクライアントのまね（M4d、検知の試験）。Debug ビルドで、手元のサーバー（127.x）相手のときだけ効く
struct Cheat
{
    bool   pitch = false;      ///< 10秒に1回、上下の向きを範囲外（20000）にする
    bool   buttons = false;    ///< 10秒に1回、使っていないボタンのビット（128）を立てる
    bool   buffer = false;     ///< 10秒に1回、バッファの申告を上限より大きく（12）する
    bool   oldView = false;    ///< 届いた GameState より 40 tick 古い tick を見ていたと申告する
    bool   viewAhead = false;  ///< 届いた GameState より 20 tick 新しい tick を見ていたと申告する
    double speed = 1.0;        ///< シムを回す速さ（1.1 なら1割速い）
    bool Any() const { return pitch || buttons || buffer || oldView || viewAhead || speed != 1.0; }
};

/// @brief --cheat= の値（カンマ区切り）を読む。知らない名前があれば false
static bool ParseCheat(const std::string& list, double speed, Cheat& out)
{
    size_t pos = 0;
    while (pos <= list.size())
    {
        size_t end = list.find(',', pos);
        if (end == std::string::npos) end = list.size();
        const std::string k = list.substr(pos, end - pos);
        if (k == "pitch") out.pitch = true;
        else if (k == "buttons") out.buttons = true;
        else if (k == "buffer") out.buffer = true;
        else if (k == "old-view") out.oldView = true;
        else if (k == "view-ahead") out.viewAhead = true;
        else if (k == "speed") out.speed = speed;
        else if (!k.empty()) return false;
        pos = end + 1;
    }
    return true;
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // ログは UTF-8（/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる。
    // Linux（EC2）は最初から UTF-8
    SetConsoleOutputCP(CP_UTF8);
#endif
    std::string host = "127.0.0.1";
    int    count = 10;
    bool   countSet = false;   ///< --count を指定したか（--demo の人数の既定を決めるのに使う）
    Mode   mode = Mode::Match;
    bool strafe = false;    ///< ラグ補償の計測用。左右へ全力往復し射撃しない
    bool demo = false;      ///< 展示の相手役：いつまでも並び続けるボット1体
    bool fight = false;     ///< 全員がデモの相手と同じ動きをする（ルールの試験用）
    double rate = 0.0;
    double duration = 30.0;
    double joinDelayMs = 0.0;   ///< 試験専用：MatchFound の後、この時間だけ待ってからゲームサーバーに入る
    GameMode gameMode = GameMode::Duel;   ///< 並ぶモード
    uint32_t netsim[6] = {};     ///< 自分の回線を悪くしてもらう：下りの遅延・揺れ・ロス%、上りの遅延・揺れ・ロス%（サーバーに --allow-dev が要る、step6・M4d）
    std::string cheatList;       ///< --cheat=（M4d）
    double cheatSpeed = 1.1;     ///< --cheat-speed=（M4d）
    bool forceRelay = false;     ///< 443番の中継を通す（N2b）
    std::string proxy;           ///< 中継の WebSocket を通すプロキシ（空なら Windows の設定）
    double rebindAtSec = 0.0;    ///< 試合が始まってこの秒数で UDP の口を作り直す（N3 の試験。0 ならしない）
    double leaveAtSec = 0.0;     ///< 試合が始まってこの秒数で自分で抜ける（版7の試験。0 なら抜けない）
    bool   resumeLeave = false;  ///< 切れたら戻らずに抜ける（版7の試験）
    bool   honestView = false;   ///< 見ていた tick を申告する（クライアントと同じ）
    double stallLenMs = 0.0;     ///< --stall：下りを止める長さ（ms。0 なら止めない）
    double stallEveryMs = 0.0;   ///< --stall：止める間隔（ms）

    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a.rfind("--host=", 0) == 0)          host = a.substr(7);
        else if (a == "--strafe")                strafe = true;
        else if (a == "--demo")                  demo = true;
        else if (a == "--fight")                 fight = true;
        else if (a.rfind("--count=", 0) == 0)  { count = atoi(a.c_str() + 8); countSet = true; }
        else if (a.rfind("--mode=", 0) == 0)     mode = (a.substr(7) == "game") ? Mode::Game : Mode::Match;
        else if (a.rfind("--rate=", 0) == 0)     rate = atof(a.c_str() + 7);
        else if (a.rfind("--duration=", 0) == 0) duration = atof(a.c_str() + 11);
        else if (a.rfind("--join-delay-ms=", 0) == 0) joinDelayMs = atof(a.c_str() + 16);
        else if (a.rfind("--netsim-down=", 0) == 0)   netsim[0] = (uint32_t)atoi(a.c_str() + 14);
        else if (a.rfind("--netsim=", 0) == 0)
        {
            const char* s = a.c_str() + 9;
            for (int k = 0; k < 6 && *s; ++k)
            {
                char* end = nullptr;
                netsim[k] = (uint32_t)strtoul(s, &end, 10);
                s = (*end == ',') ? end + 1 : end;
            }
        }
        else if (a.rfind("--cheat=", 0) == 0)      cheatList = a.substr(8);
        else if (a.rfind("--cheat-speed=", 0) == 0) cheatSpeed = atof(a.c_str() + 14);
        else if (a == "--force-relay")           forceRelay = true;
        else if (a.rfind("--proxy=", 0) == 0)    proxy = a.substr(8);
        else if (a.rfind("--rebind-at=", 0) == 0) rebindAtSec = atof(a.c_str() + 12);
        else if (a.rfind("--leave-at=", 0) == 0)  leaveAtSec = atof(a.c_str() + 11);
        else if (a == "--resume-leave")          resumeLeave = true;
        else if (a == "--honest-view")           honestView = true;
        else if (a.rfind("--stall=", 0) == 0)
        {
            char* end = nullptr;
            stallLenMs = strtod(a.c_str() + 8, &end);
            stallEveryMs = (*end == ',') ? atof(end + 1) * 1000.0 : 0.0;
            if (stallLenMs <= 0.0 || stallEveryMs <= stallLenMs)
            {
                printf("--stall=MS,S は、止める長さ（ms）と間隔（秒）です。間隔は止める長さより長くします\n");
                return 1;
            }
        }
        else if (a.rfind("--game-mode=", 0) == 0)
        {
            std::string m = a.substr(12);
            gameMode = (m == "team") ? GameMode::Team : (m == "ffa") ? GameMode::FreeForAll : GameMode::Duel;
        }
    }

    // 展示の相手役は止まらないボットなので、対戦まで進み、終わりの時間は決め打ちにする。
    // 人数は既定で1（1対1 の相手）。2対2・4人戦には --count=3 を付ける（step4d）
    if (demo) { mode = Mode::Game; duration = 1e9; if (!countSet) count = 1; }
    Cheat cheat;
    if (!ParseCheat(cheatList, cheatSpeed, cheat) || cheat.speed <= 0.0)
    {
        printf("--cheat は pitch・buttons・buffer・speed・old-view・view-ahead のカンマ区切り、--cheat-speed は正の数です\n");
        return 1;
    }
    if (fight) mode = Mode::Game;

    if (enet_initialize() != 0) { printf("enet_initialize failed\n"); return 1; }
    g_t0 = clk::now();

    // ゲームサーバーの住所は MatchFound で受け取る（Bot::gameAddr）
    ENetAddress mmAddr{};
    enet_address_set_host(&mmAddr, host.c_str());   mmAddr.port = MATCH_PORT;
    // 開発用の鍵を信じてよいかは、本当のサーバーの住所で決める（中継のときは、つなぐ先が手元の橋になる）
    const bool trustDevKey = IsLoopbackHost(mmAddr.host);
    // 改造のまね（M4d）は、Debug ビルドで手元のサーバー（127.x）相手のときだけ。本番のサーバーへは送らない
    if (cheat.Any())
    {
#ifdef NDEBUG
        printf("[LOAD] --cheat は Debug ビルドだけです（無視しました）\n");
        cheat = Cheat{};
#else
        if (!trustDevKey)
        {
            printf("[LOAD] --cheat は手元のサーバー（127.x）相手のときだけです（無視しました）\n");
            cheat = Cheat{};
        }
        else
        {
            printf("[LOAD] 改造のまね：%s%s%s%s%s速さ %.2f 倍\n", cheat.pitch ? "pitch " : "", cheat.buttons ? "buttons " : "",
                cheat.buffer ? "buffer " : "", cheat.oldView ? "old-view " : "", cheat.viewAhead ? "view-ahead " : "", cheat.speed);
        }
#endif
    }
#ifdef _WIN32
    Relay::Bridge relay;
    uint32_t relayOpens = 1;   ///< 前に見た、中継の WebSocket を開いた回数（増えたら引っ越しで知らせる。N3）
    if (forceRelay)
    {
        Relay::Bridge::Options o;
        o.host = host;
        o.proxy = proxy;
        o.log = [](const std::string& s) { printf("%s\n", s.c_str()); fflush(stdout); };
        relay.Start(o);
        if (!relay.WaitOpen(5000)) { printf("[LOAD] 中継が開きません: %s\n", relay.LastError().c_str()); return 1; }
        enet_address_set_host(&mmAddr, "127.0.0.1");
        mmAddr.port = relay.LocalPortFor(MATCH_PORT);
    }
#else
    if (forceRelay) { printf("--force-relay は Windows だけです\n"); return 1; }
#endif

    // マッチング用と対戦用でホストを分ける（実クライアントと同じ構成）
    ENetHost* mmHost = enet_host_create(nullptr, count + 2, 1, 0, 0);
    ENetHost* gameHost = enet_host_create(nullptr, count + 2, 1, 0, 0);
    if (!mmHost || !gameHost) { printf("enet_host_create failed\n"); return 1; }

    // 実体は最初に確保し、以後リサイズしない（peer->data のポインタを安定させるため）
    std::vector<Bot> bots(count);
    for (int i = 0; i < count; ++i) { bots[i].id = i; bots[i].rng = 12345u + i * 2654435761u; }
    // 引っ越しの問いを ENet より先に受ける（N3）
    g_bots = &bots;
    gameHost->intercept = GameIntercept;

    // 引っ越しの集計（N3）
    int migStarted = 0, migRecovered = 0, migGaveUp = 0, rebinds = 0;
    std::vector<double> migMs;    ///< 始めてから通信が戻るまで
    std::vector<double> stallMs;  ///< GameState が止まっていた長さ
    double rebindDoneFor = -1.0;  ///< 作り直しを済ませた試合（bots[0] の tInGame）

    static const char* GAME_MODE_NAMES[] = { "duel", "team", "ffa" };
    printf("[LOAD] host=%s count=%d mode=%s game-mode=%s rate=%.1f duration=%.0fs%s%s\n",
        host.c_str(), count, (mode == Mode::Match ? "match" : "game"),
        GAME_MODE_NAMES[(int)gameMode], rate, duration, fight ? " fight" : "", forceRelay ? " relay" : "");
    fflush(stdout);
    if (joinDelayMs > 0.0) { printf("[DEMO] join delay %.0fms (test)\n", joinDelayMs); fflush(stdout); }

    int    spawned = 0;
    double lastMs = NowMs();
    double inputAccum = 0.0;
    double reportAccum = 0.0;
    double burstDoneMs = -1.0;

    while (NowMs() < duration * 1000.0)
    {
        double now = NowMs();
        double dt = now - lastMs;
        lastMs = now;

        // --- 投入 ---
        int want = (rate <= 0.0) ? count : (int)(now / 1000.0 * rate) + 1;
        if (want > count) want = count;
        while (spawned < want)
        {
            Bot& b = bots[spawned];
            b.tSpawn = NowMs();
            b.mmPeer = enet_host_connect(mmHost, &mmAddr, 1, 0);
            if (b.mmPeer) { b.mmPeer->data = &b; b.state = St::MMConnecting; }
            else { b.state = St::Failed; }
            ++spawned;
        }

        // --- マッチングサーバーとの通信 ---
        ENetEvent ev{};
        while (enet_host_service(mmHost, &ev, 0) > 0)
        {
            Bot* b = ev.peer ? (Bot*)ev.peer->data : nullptr;
            if (ev.type == ENET_EVENT_TYPE_CONNECT && b)
            {
                SendHello(b->mmPeer, b->mmChannel);   // 並ぶのは握手が済んでから
            }
            else if (ev.type == ENET_EVENT_TYPE_RECEIVE && b && !b->mmChannel.IsSecure()
                && ev.packet->dataLength >= 1 && ev.packet->data[0] == (uint8_t)SecurePacketType::ServerHello)
            {
                if (FinishHello(b->mmChannel, trustDevKey, ev.packet, "ロビー"))
                {
                    JoinQueuePacket pkt{};   // 版は初期値のまま
                    pkt.mode = gameMode;
                    SecureSend(b->mmPeer, b->mmChannel, &pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);
                    b->state = St::Queued;
                    b->tJoin = NowMs();
                }
                else b->state = St::Failed;
                enet_packet_destroy(ev.packet);
            }
            else if (ev.type == ENET_EVENT_TYPE_RECEIVE)
            {
                // 握手の後は包んだパケットだけ。握手の前に読むのは、版違いの Rejected（暗号化されていない）だけ
                bool readable = (b != nullptr);
                if (b && b->mmChannel.IsSecure())
                    readable = SecureOpen(b->mmChannel, ev.packet) == SecureChannel::OpenResult::Ok;
                else if (b)
                    readable = ev.packet->dataLength >= 1 && (MatchPacketType)ev.packet->data[0] == MatchPacketType::Rejected;

                const size_t n = ev.packet->dataLength;
                MatchPacketType t{};
                if (n >= 1) std::memcpy(&t, ev.packet->data, sizeof(t));

                if (!readable) { /* 捨てる */ }
                else if (b && t == MatchPacketType::MatchFound && b->state == St::Queued)
                {
                    // 入口のパケットは後ろに足すだけなので、知っている長さ以上なら読む
                    MatchFoundPacket mf{};
                    if (n >= sizeof(mf)) std::memcpy(&mf, ev.packet->data, sizeof(mf));
                    if (n < sizeof(mf) || mf.version != PROTOCOL_VERSION)
                    {
                        // 古いサーバー（EC2 への入れ忘れ）。繋がずに止める
                        printf("[DEMO] MatchFound の版が違う (%zuB, v%u)\n", n, (unsigned)mf.version);
                        fflush(stdout);
                        b->state = St::Failed;
                    }
                    else
                    {
                        b->tMatch = NowMs();
                        b->state = St::Matched;
                        b->sessionID = mf.sessionID;
                        std::memcpy(b->token, mf.sessionToken, SESSION_TOKEN_BYTES);
                        // 0 ならロビーと同じ住所
                        b->gameAddr.host = mf.gameHost ? mf.gameHost : mmAddr.host;
                        b->gameAddr.port = mf.gamePort;
#ifdef _WIN32
                        // 中継のときは、ゲームサーバーへも手元の橋を通す
                        if (forceRelay) b->gameAddr.port = relay.LocalPortFor(mf.gamePort);
#endif
                        printf("[DEMO] MatchFound sid=%llu port=%u\n",
                            (unsigned long long)mf.sessionID, (unsigned)mf.gamePort);
                        fflush(stdout);
                    }
                }
                else if (b && t == MatchPacketType::Rejected && n >= sizeof(RejectedPacket))
                {
                    RejectedPacket rj{};
                    std::memcpy(&rj, ev.packet->data, sizeof(rj));
                    printf("[DEMO] rejected: reason=%u server accepts v%u-v%u (we are v%u)\n",
                        (unsigned)rj.reason, (unsigned)rj.minVersion, (unsigned)rj.maxVersion,
                        (unsigned)PROTOCOL_VERSION);
                    fflush(stdout);
                    b->state = St::Failed;
                }
                enet_packet_destroy(ev.packet);
            }
            else if (ev.type == ENET_EVENT_TYPE_DISCONNECT && b)
            {
                // もう取り替えたピアの知らせは無視する。これが無いと、古いピアの
                // 遅れて届いた切断が、並び直すために始めたばかりの接続を潰してしまう。
                if (ev.peer != b->mmPeer) { /* 古いピア */ }
                else if (b->state == St::MMConnecting || b->state == St::Queued)
                    b->state = St::Failed;
            }
        }

        // --- Matched の後処理（モードで分岐）---
        for (auto& b : bots)
        {
            if (b.state != St::Matched) continue;
            // 試験専用：マッチングが決まった後、しばらくゲームサーバーに入らない。
            // 固まった、または落ちた相手を真似る。
            if (joinDelayMs > 0.0 && NowMs() - b.tMatch < joinDelayMs) continue;
            if (mode == Mode::Match)
            {
                // マッチング単体の試験なのでここで離脱
                if (b.mmPeer) { enet_peer_disconnect(b.mmPeer, 0); b.mmPeer = nullptr; }
                b.state = St::InGame;   // 完了扱い（集計を簡単にするため使い回す）
            }
            else
            {
                if (b.mmPeer) { enet_peer_disconnect(b.mmPeer, 0); b.mmPeer = nullptr; }
                b.gamePeer = enet_host_connect(gameHost, &b.gameAddr, 1, 0);
                if (b.gamePeer) { b.gamePeer->data = &b; b.state = St::GameConnecting; }
                else
                {
                    printf("[DEMO] game connect failed (no free peer slot)\n");
                    fflush(stdout);
                    b.state = St::Failed;
                }
            }
        }

        // --- ゲームサーバーとの通信 ---
        while (enet_host_service(gameHost, &ev, 0) > 0)
        {
            Bot* b = ev.peer ? (Bot*)ev.peer->data : nullptr;
            if (ev.type == ENET_EVENT_TYPE_CONNECT && b)
            {
                // 戻る途中なら、ResumeSession が届くまで試合の中には戻さない（入力を送らない）
                if (b->state == St::Resuming) b->resumeLinked = true;
                else
                {
                    b->state = St::InGame;
                    b->tInGame = NowMs();
                }
                enet_peer_throttle_configure(b->gamePeer, ENET_PEER_PACKET_THROTTLE_INTERVAL, 0, 0);   // クライアントと同じく ENet の絞りを切る
                SendHello(b->gamePeer, b->gameChannel);   // 名乗るのは握手が済んでから
            }
            else if (ev.type == ENET_EVENT_TYPE_RECEIVE && b && !b->gameChannel.IsSecure())
            {
                // 握手の前に受けるのは握手2だけ（版違いの MatchCancelled は読まずに、切断で畳む）
                if (ev.packet->dataLength >= 1 && ev.packet->data[0] == (uint8_t)SecurePacketType::ServerHello)
                {
                    if (FinishHello(b->gameChannel, trustDevKey, ev.packet, "ゲームサーバー"))
                    {
                        // 名乗る。これが無いとスロットが埋まらない
                        JoinSessionPacket jp{};
                        jp.sessionID = b->sessionID;
                        std::memcpy(jp.token, b->token, SESSION_TOKEN_BYTES);
                        jp.leave = (resumeLeave && b->state == St::Resuming) ? 1 : 0;   // 戻らずに抜ける（版7の試験）
                        SecureSend(b->gamePeer, b->gameChannel, &jp, sizeof(jp), ENET_PACKET_FLAG_RELIABLE);
                    }
                    else b->state = St::Failed;
                }
                enet_packet_destroy(ev.packet);
            }
            else if (ev.type == ENET_EVENT_TYPE_RECEIVE)
            {
                // ほどけないもの（書き換え・送り直し）は読まずに捨てる
                if (b && SecureOpen(b->gameChannel, ev.packet) == SecureChannel::OpenResult::Ok
                    && ev.packet->dataLength >= sizeof(PacketType))
                {
                    b->migrate.NoteReceived();   // 引っ越しの途中なら、サーバーが新しい住所へ送り始めた印
                    PacketType pt{};
                    std::memcpy(&pt, ev.packet->data, sizeof(pt));

                    if (pt == PacketType::GameStart
                        && ev.packet->dataLength >= sizeof(GameStartPacket))
                    {
                        GameStartPacket gp{};
                        std::memcpy(&gp, ev.packet->data, sizeof(gp));
                        b->slot = gp.playerID;
                        b->matchMode = gp.mode;
                        b->started = true;          // ここから後に切れたら、戻りに行く（A2）
                        b->leaveAtMs = (leaveAtSec > 0.0) ? NowMs() + leaveAtSec * 1000.0 : 0.0;   // 版7の試験
                        b->graceMs = gp.graceMs;
                        b->lastServerTick = 0;      // tick は試合ごとに 0 から数え直す（改造のまねの申告に使う、M4d）
                        b->histView[0] = b->histView[1] = b->histView[2] = 0;
                        b->stallAtMs = (stallLenMs > 0.0) ? NowMs() + stallEveryMs : 0.0;   // 下りが止まったまね
                        b->migrate.Begin(b->gameChannel, b->sessionID, gp.playerID);   // 席が決まったので引っ越しができる（N3）
                        // 試験の台本が、どのボットがどの席（チーム）かを知るのに使う
                        printf("[DEMO] GameStart slot=%u mode=%u\n", (unsigned)gp.playerID, (unsigned)gp.mode);
                        fflush(stdout);
                        // 自分の回線を悪くしてもらう（ATD と誤検知の計測用）。ほかの人の設定は消えない（step6・M4d）
                        if (netsim[0] || netsim[1] || netsim[2] || netsim[3] || netsim[4] || netsim[5])
                        {
                            NetSimPacket ns{};
                            ns.targetID = gp.playerID;
                            ns.enabled = 1;
                            ns.downLatencyMs = netsim[0];
                            ns.downJitterMs = netsim[1];
                            ns.downLossPct = netsim[2];
                            ns.upLatencyMs = netsim[3];
                            ns.upJitterMs = netsim[4];
                            ns.upLossPct = netsim[5];
                            SecureSend(b->gamePeer, b->gameChannel, &ns, sizeof(ns), ENET_PACKET_FLAG_RELIABLE);
                        }
                    }
                    else if (pt == PacketType::GameState
                        && ev.packet->dataLength >= GAME_STATE_HEADER_SIZE
                        && !Stalled(*b, NowMs(), stallLenMs, stallEveryMs))
                    {
                        // 人数分だけ届く。人数が上限以下で、長さがぴったりのときだけ使う
                        const size_t n = ev.packet->dataLength;
                        GameStatePacket gs{};
                        std::memcpy(&gs, ev.packet->data, n < sizeof(gs) ? n : sizeof(gs));
                        if (gs.playerCount <= MAX_PLAYERS && n == GameStateWireSize(gs.playerCount)
                            && b->slot < gs.playerCount)
                        {
                            b->myX = gs.players[b->slot].x; b->myY = gs.players[b->slot].y; b->myZ = gs.players[b->slot].z;

                            // 狙うのは、生きている敵のうちいちばん近い人。自分と味方（同じチーム）は狙わない
                            const uint8_t myTeam = TeamOf(b->matchMode, b->slot);
                            float best = 1e30f;
                            b->hasTarget = false;
                            for (uint8_t i = 0; i < gs.playerCount; ++i)
                            {
                                if (TeamOf(b->matchMode, i) == myTeam || gs.players[i].hp == 0) continue;
                                float dx = gs.players[i].x - b->myX, dz = gs.players[i].z - b->myZ;
                                float d2 = dx * dx + dz * dz;
                                if (d2 < best)
                                {
                                    best = d2;
                                    b->oppX = gs.players[i].x; b->oppY = gs.players[i].y; b->oppZ = gs.players[i].z;
                                    b->hasTarget = true;
                                }
                            }
                            b->myAmmo = gs.auth.wAmmo;   // auth は自分の武器の状態
                            if (gs.serverTick > b->lastServerTick) b->lastServerTick = gs.serverTick;   // 改造のまねの申告に使う（M4d）
                            b->haveState = true;
                            ++b->gsRecv;

                            // 引っ越しを始めた後、最初の長い間隔が「止まっていた長さ」（N3）
                            const double t = NowMs();
                            b->net.OnState(gs.seq, gs.serverTick, t);   // 回線の数字（版6）
                            if (b->nextStatsMs == 0.0) b->nextStatsMs = t + CLIENT_STATS_INTERVAL_MS;
                            if (b->watchGap && b->watchUntilMs > 0.0 && t > b->watchUntilMs) b->watchGap = false;   // 0.1 秒より短かった
                            if (b->watchGap && b->lastGsMs > 0.0 && t - b->lastGsMs > 100.0)
                            {
                                stallMs.push_back(t - b->lastGsMs);
                                printf("[MIGRATE] bot=%d GameState が %.0fms 止まりました\n", b->id, t - b->lastGsMs);
                                fflush(stdout);
                                b->watchGap = false;
                            }
                            b->lastGsMs = t;
                        }
                    }
                    else if (pt == PacketType::MapData
                        && ev.packet->dataLength >= offsetof(MapDataPacket, obstacles))
                    {
                        // 障害物の箱を覚える。壁越しの敵を撃たずに回り込むため（step4d）。
                        // 中心と半分の大きさは固定小数（Fixed の raw）で届く
                        MapDataPacket md{};
                        const size_t n = ev.packet->dataLength;
                        std::memcpy(&md, ev.packet->data, n < sizeof(md) ? n : sizeof(md));
                        b->walls.clear();
                        for (int i = 0; i < md.count && i < MAX_OBSTACLES; ++i)
                        {
                            const MapObstacle& o = md.obstacles[i];
                            b->walls.push_back({
                                Fixed::FromRaw(o.cx - o.hx).ToFloat(), Fixed::FromRaw(o.cy - o.hy).ToFloat(),
                                Fixed::FromRaw(o.cz - o.hz).ToFloat(), Fixed::FromRaw(o.cx + o.hx).ToFloat(),
                                Fixed::FromRaw(o.cy + o.hy).ToFloat(), Fixed::FromRaw(o.cz + o.hz).ToFloat() });
                        }
                    }
                    else if (pt == PacketType::ResumeSession && b->state == St::Resuming
                        && ev.packet->dataLength >= sizeof(ResumeSessionPacket))
                    {
                        // 試合に戻れた。サーバーはこの席の入力を、次に届いた番号から組み直す
                        ResumeSessionPacket rp{};
                        std::memcpy(&rp, ev.packet->data, sizeof(rp));
                        b->slot = rp.playerID;
                        b->matchMode = rp.mode;
                        b->graceMs = rp.graceMs;
                        b->migrate.Begin(b->gameChannel, b->sessionID, rp.playerID);   // 新しい接続の鍵で（N3）
                        for (int k = 0; k < 3; ++k) b->histBtn[k] = 0;   // 切れる前のボタンを重ねて送らない
                        b->haveState = false;   // 古い位置を狙って撃たない。次の GameState から動く
                        // 抜けていた間に進んだ連番を、下りのロスに数えない（版6）
                        b->net = NetMeter{}; b->nextStatsMs = 0.0; b->lastGsMs = 0.0;
                        b->state = St::InGame;
                        printf("[DEMO] bot=%d slot=%u 試合に戻りました（%.1f 秒）\n",
                            b->id, (unsigned)b->slot, (NowMs() - b->resumeStartMs) / 1000.0);
                        fflush(stdout);
                    }
                    else if (pt == PacketType::MatchCancelled)
                    {
                        // 入ろうとした試合がもう無い（相手が来なかった・戻る前に終わった・猶予が切れた）、
                        // または「抜ける」を受け付けた（版7）。直後に切断が来る
                        MatchCancelledPacket cp{};
                        if (ev.packet->dataLength >= sizeof(cp)) std::memcpy(&cp, ev.packet->data, sizeof(cp));
                        if (cp.reason == CANCEL_LEFT)
                        {
                            printf("[DEMO] bot=%d slot=%u 戻らずに試合から抜けました\n", b->id, (unsigned)b->slot);
                            fflush(stdout);
                        }
                        else if (b->state == St::Resuming)
                        {
                            printf("[DEMO] bot=%d slot=%u 戻る前に試合が終わっていました。並び直します\n", b->id, (unsigned)b->slot);
                            fflush(stdout);
                        }
                        b->state = St::Failed;
                    }
                    else if (pt == PacketType::GameEnd)
                    {
                        b->state = St::Failed;   // デモ：並び直す合図
                    }
                    else if (pt == PacketType::Kicked && ev.packet->dataLength >= sizeof(KickedPacket))
                    {
                        // 外された（版6、M4 の検知の試験で使う）。サーバーが接続を切るので、デモは並び直す
                        KickedPacket kp{};
                        std::memcpy(&kp, ev.packet->data, sizeof(kp));
                        printf("[DEMO] bot=%d slot=%u 試合から外されました 理由=%u\n", b->id, (unsigned)b->slot, (unsigned)kp.reason);
                        fflush(stdout);
                        b->state = St::Failed;
                    }
                    else if (pt == PacketType::PlayerConn && ev.packet->dataLength >= sizeof(PlayerConnPacket))
                    {
                        // ほかの人の接続の変化（A2）。試験で、知らせが届いたかを見るためにログに出すだけ
                        PlayerConnPacket pc{};
                        std::memcpy(&pc, ev.packet->data, sizeof(pc));
                        static const char* const names[] = { "接続が切れました", "戻りました", "抜けました", "外されました" };
                        printf("[DEMO] bot=%d slot=%u P%u %s\n", b->id, (unsigned)b->slot, pc.slot + 1u,
                            pc.state <= PCONN_KICKED ? names[pc.state] : "?");
                        fflush(stdout);
                    }
                }
                enet_packet_destroy(ev.packet);
            }
            else if (ev.type == ENET_EVENT_TYPE_DISCONNECT && b)
            {
                if (ev.peer != b->gamePeer) { /* もう取り替えたピア */ }
                else if (demo && b->started && b->state == St::InGame) BeginResume(*b, NowMs());   // 試合の途中で切れた（A2）
                else if (b->state == St::Resuming)
                {
                    // 戻る途中の接続が切れた。次の試行は下のループで
                    b->gamePeer = nullptr;
                    b->resumeLinked = false;
                }
                else b->state = St::Failed;
            }
        }

        // --- 引っ越し（N3）：サーバーから1秒返事が無ければ、今の住所を知らせる ---
#ifdef _WIN32
        // 中継の WebSocket を開き直したら、RelayServer の UDP の口が変わる。返事が止まるのを待たずに知らせる
        if (forceRelay && relay.OpenCount() != relayOpens)
        {
            relayOpens = relay.OpenCount();
            for (auto& b : bots) b.migrate.Request();
        }
#endif
        for (auto& b : bots)
        {
            if (b.state != St::InGame || !b.gamePeer) continue;
            switch (b.migrate.Update(gameHost, b.gamePeer))
            {
            case MigrateClient::Event::Started:
                ++migStarted;
                b.watchGap = true;
                b.watchUntilMs = 0.0;
                printf("[MIGRATE] bot=%d slot=%u %s\n", b.id, (unsigned)b.slot, b.migrate.StartedByRequest()
                    ? "中継を開き直したので、今の住所を知らせます" : "サーバーからの返事が止まりました。今の住所を知らせます");
                fflush(stdout);
                b.relayReopenAsked = false;
                break;
            case MigrateClient::Event::Recovered:
                ++migRecovered;
                b.watchUntilMs = now + 500.0;   // 止まりは、たいてい戻る前に届き直した GameState で数え終わっている
                migMs.push_back(b.migrate.ElapsedMs());
                printf("[MIGRATE] bot=%d slot=%u 通信が戻りました（%.0fms）\n", b.id, (unsigned)b.slot, b.migrate.ElapsedMs());
                fflush(stdout);
                break;
            case MigrateClient::Event::GaveUp:
                ++migGaveUp;
                b.watchGap = false;
                // デモは、クライアントと同じくつなぎ直して試合に戻りに行く（A2）。負荷試験は今までどおり抜ける
                if (demo && b.started)
                {
                    printf("[MIGRATE] bot=%d slot=%u 3秒で戻りません。つなぎ直します\n", b.id, (unsigned)b.slot);
                    fflush(stdout);
                    BeginResume(b, now);
                    break;
                }
                printf("[MIGRATE] bot=%d slot=%u 3秒で戻りません。試合から抜けます\n", b.id, (unsigned)b.slot);
                fflush(stdout);
                enet_peer_reset(b.gamePeer);   // サーバーへは知らせない（届かない）
                b.gamePeer = nullptr;
                b.migrate.Reset();
                b.state = St::Failed;
                break;
            default:
                break;
            }
#ifdef _WIN32
            // 返事が止まったままなら、中継の TCP が送り直しの待ちで詰まっているかもしれない。開き直す（5秒に1回まで）。
            // 止まってすぐではなく、引っ越しを始めて1秒たっても戻らないとき（A3。クライアントと同じ）
            if (forceRelay && Relay::ShouldReopen(b.migrate.IsActive(), b.migrate.StartedByRequest(), b.relayReopenAsked, b.migrate.ElapsedMs()))
            {
                relay.Reopen();
                b.relayReopenAsked = true;
            }
#endif
        }

        // --- 回線の数字を1秒ごとにサーバーへ（版6、管理ページに出る）。ボットの印を付ける ---
        for (auto& b : bots)
        {
            if (b.state != St::InGame || !b.gamePeer || b.nextStatsMs == 0.0 || now < b.nextStatsMs) continue;
            b.nextStatsMs = now + CLIENT_STATS_INTERVAL_MS;
            ClientStatsValues v;
            v.rttMs = (float)b.gamePeer->roundTripTime;
            v.rttJitterMs = (float)b.gamePeer->roundTripTimeVariance;
            v.arrivalJitterMs = (float)b.net.jitterMs;
            v.inLossPct = (float)b.net.lossPct;
            v.fps = 0.0f;   // ボットは画面を描かない
            v.tickRate = (float)b.net.tickRate;
            v.flags = (uint8_t)(CLIENT_STATS_BOT | (forceRelay ? CLIENT_STATS_RELAY : 0));
            const ClientStatsPacket p = PackClientStats(v);
            SecureSend(b.gamePeer, b.gameChannel, &p, sizeof(p), ENET_PACKET_FLAG_UNSEQUENCED);
        }

        // --- 試験：試合が始まって --leave-at 秒たったら、自分で抜ける（版7）---
        for (auto& b : bots)
        {
            if (b.state != St::InGame || !b.gamePeer || b.leaveAtMs == 0.0 || now < b.leaveAtMs) continue;
            b.leaveAtMs = 0.0;
            LeaveMatchPacket lp{};
            lp.reason = LEAVE_MENU;
            SecureSend(b.gamePeer, b.gameChannel, &lp, sizeof(lp), ENET_PACKET_FLAG_RELIABLE);
            // 届いてから切る。すぐ切ると（disconnect_now）、サーバーの ENet は同じ受け取りの中で切断を処理するときに、
            // まだ渡していない LeaveMatch を捨ててしまう（ただの切断になる）。このピアはもう使わないので手放す
            enet_peer_disconnect_later(b.gamePeer, 0);
            b.gamePeer = nullptr;
            printf("[DEMO] bot=%d slot=%u 自分で試合から抜けました\n", b.id, (unsigned)b.slot);
            fflush(stdout);
            b.state = St::Failed;
        }

        // --- 試験：試合が始まって --rebind-at 秒たったら、UDP の口を作り直す（1試合に1回。N3）---
        if (rebindAtSec > 0.0 && !bots.empty())
        {
            const Bot& b0 = bots[0];
            if (b0.state == St::InGame && b0.haveState && b0.tInGame != rebindDoneFor
                && now - b0.tInGame >= rebindAtSec * 1000.0)
            {
                rebindDoneFor = b0.tInGame;
                if (RebindHostSocket(gameHost))
                {
                    ++rebinds;
                    printf("[MIGRATE] UDP の口を作り直しました（試合開始から %.1f 秒）\n", (now - b0.tInGame) / 1000.0);
                    fflush(stdout);
                }
            }
        }

        // --- デモ：試合の途中で切れたら、席の鍵で同じ試合へ戻りに行く（A2）。サーバーの猶予より少し長く粘り、
        //     戻れなければ並び直す（試合はサーバーが畳んでいる）。会場の回線が一瞬切れても、来場者の相手が消えないように ---
        for (auto& b : bots)
        {
            if (b.state != St::Resuming) continue;
            // 2対2・4人戦は席が試合の終わりまで空いている（版7）。戻れないと分かるのはサーバーが「試合は無い」と返したとき。
            // 届かない回線で試し続けないよう、上限は1時間にする
            const double giveupMs = (b.graceMs == GRACE_UNTIL_END) ? DEMO_RESUME_CAP_MS : b.graceMs + DEMO_RESUME_MARGIN_MS;
            if (now - b.resumeStartMs >= giveupMs)
            {
                printf("[DEMO] bot=%d slot=%u 猶予のうちに戻れませんでした。並び直します\n", b.id, (unsigned)b.slot);
                fflush(stdout);
                b.state = St::Failed;   // 下の並び直しへ
                continue;
            }
            // つながった後は、握手と ResumeSession を待つ。つながらないまま時間が来たら、接続を作り直す
            if (b.resumeLinked || now < b.resumeNextMs) continue;
            if (b.gamePeer) { enet_peer_reset(b.gamePeer); b.gamePeer = nullptr; }
            b.resumeNextMs = now + DEMO_RESUME_RETRY_MS;
            b.gamePeer = enet_host_connect(gameHost, &b.gameAddr, 1, 0);
            if (b.gamePeer) b.gamePeer->data = &b;
        }

        // --- デモ：試合が終わったら並び直す。次の来場者のために、
        //     いつも相手が待っているようにする。2対2・4人戦の3体も1体ずつ並び直す（step4d）---
        for (auto& b : bots)
        {
            if (!demo || b.state != St::Failed) continue;
            if (b.gamePeer) { enet_peer_disconnect_now(b.gamePeer, 0); b.gamePeer = nullptr; }
            if (b.mmPeer) { enet_peer_disconnect_now(b.mmPeer, 0);   b.mmPeer = nullptr; }

            if (b.requeueAtMs == 0.0)
            {
                // すぐに並ぶと、サーバーが古いセッションを片付けるのと競り合う。
                // 待つことで、来場者が結果の画面を読む時間もできる。
                b.requeueAtMs = now + DEMO_REQUEUE_MS;
            }
            else if (now >= b.requeueAtMs)
            {
                b.tick = 0; b.gsRecv = 0; b.slot = 0;
                b.matchMode = GameMode::Duel; b.hasTarget = false;
                b.myAmmo = 30; b.haveState = false;
                b.fireCooldown = 0; b.strafeTimer = 0; b.strafeDir = 1;
                b.aimErr = 0.0; b.aimErrGoal = 0.0;
                b.walls.clear(); b.blockedTicks = 0;   // 次の試合のマップは MapData で届き直す
                b.sessionID = 0; std::memset(b.token, 0, SESSION_TOKEN_BYTES);
                b.migrate.Reset(); b.lastGsMs = 0.0; b.watchGap = false; b.watchUntilMs = 0.0;
                b.net = NetMeter{}; b.nextStatsMs = 0.0;   // 回線の数字は試合ごとに数え直す（版6）
                b.started = false; b.resumeLinked = false;  // 次の試合の GameStart から、また戻れる（A2）
                for (int k = 0; k < 3; ++k)
                {
                    b.histBtn[k] = 0; b.histYaw[k] = 0; b.histPitch[k] = 0;
                }
                b.requeueAtMs = 0.0;

                b.tSpawn = now;
                b.mmPeer = enet_host_connect(mmHost, &mmAddr, 1, 0);
                if (b.mmPeer) { b.mmPeer->data = &b; b.state = St::MMConnecting; }
            }
        }

        // --- 60Hz で PlayerInput を送る（対戦モードのみ）---
        if (mode == Mode::Game)
        {
            inputAccum += dt;
            // コンソールの窓が選択モードの間はプロセス全体が止まるし、
            // スケジューラーに止められることもある。これが無いと、ボットは逃した tick を
            // 一度に全部送り、サーバーは追いつきに上限があるので吸い出せない。
            // クライアントと同じ上限。
            if (inputAccum > 250.0) inputAccum = 250.0;
            const double tickMs = TICK_MS / cheat.speed;   // 改造のまね：シムを速く回す（M4d）
            while (inputAccum >= tickMs)
            {
                inputAccum -= tickMs;
                for (auto& b : bots)
                {
                    if (b.state != St::InGame || !b.gamePeer) continue;

                    // xorshift で適当に動き回る入力を作る
                    b.rng ^= b.rng << 13; b.rng ^= b.rng >> 17; b.rng ^= b.rng << 5;
                    uint8_t  buttons;
                    uint16_t yaw;
                    if (strafe)
                    {
                        // ラグ補償の計測用：0.5秒ごとに左右へ全力ストレイフし、向きは固定。
                        // ランダム移動だと移動量が安定せず、乱数ヨーの射撃がログを汚すため撃たせない。
                        buttons = ((b.tick / 30) & 1) ? BTN_LEFT : BTN_RIGHT;
                        yaw = 0;
                    }
                    else if (demo || fight)
                    {
                        buttons = 0;
                        yaw = b.histYaw[0];

                        // 自分が倒れていても撃つのはやめない（倒れた人の弾をサーバーが捨てるかの確認を兼ねる）。
                        // 狙える敵がいなければ止まって待つ
                        if (b.haveState && b.hasTarget)
                        {
                            float dx = b.oppX - b.myX, dz = b.oppZ - b.myZ;
                            float dist = std::sqrt(dx * dx + dz * dz);

                            // 相手の方を向く。Angle16 では 0 が +Z、16384 が +X。
                            double aim = std::atan2((double)dx, (double)dz);

                            // わざと外す。狙いが完璧だと試合にならない。
                            // ずれは毎 tick 引き直さず、BOT_AIM_DRIFT_TICKS ごとに行き先を引いて、毎 tick そこへ少しずつ寄せる。
                            // 毎 tick 引き直していたときは、向きが 1/60 秒ごとに最大 ±2.9° 跳ね、観戦の画面が細かく震えた（E）
                            if (b.tick % BOT_AIM_DRIFT_TICKS == 0)
                            {
                                b.rng ^= b.rng << 13; b.rng ^= b.rng >> 17; b.rng ^= b.rng << 5;
                                b.aimErrGoal = ((double)(b.rng & 0xFFFF) / 65536.0 - 0.5) * BOT_AIM_ERROR;
                            }
                            b.aimErr += (b.aimErrGoal - b.aimErr) * BOT_AIM_FOLLOW;
                            yaw = (uint16_t)(int32_t)llround(
                                (aim + b.aimErr) * (65536.0 / 6.283185307179586));

                            // 距離を保つ。遠ければ近づき、近ければ下がる。
                            if (dist > 14.0f)     buttons |= BTN_FWD;
                            else if (dist < 6.0f) buttons |= BTN_BACK;

                            // 横に動き続ける。止まっていたらただの的。
                            // 敵が壁の向こうなら、同じ向きへ動き続けて回り込む。敵の方を向いたまま
                            // 横へ動くので、壁の端を回って視線が通る所へ出る（step4d）
                            const bool clear = LineOfSight(b);
                            if (clear)
                            {
                                b.blockedTicks = 0;
                                if (++b.strafeTimer >= BOT_STRAFE_TICKS)
                                {
                                    b.strafeTimer = 0; b.strafeDir = -b.strafeDir;
                                }
                            }
                            else if (++b.blockedTicks % BOT_DETOUR_TICKS == 0)
                            {
                                b.strafeDir = -b.strafeDir;   // しばらく抜けられない。反対へ回る
                            }
                            buttons |= (b.strafeDir > 0) ? BTN_RIGHT : BTN_LEFT;

                            // 弾が切れたらリロード。押した瞬間だけで反応するので、
                            // 押しっぱなしでも害は無い。
                            if (b.myAmmo <= 0)
                            {
                                buttons |= BTN_RELOAD;
                            }
                            else if (b.fireCooldown > 0) --b.fireCooldown;
                            else if (dist < 25.0f && clear)   // 壁越しには撃たない（当たらない）
                            {
                                buttons |= BTN_SHOOT; b.fireCooldown = BOT_FIRE_TICKS;
                            }

                            // 止まってから撃つ。撃つ tick も、動くキーは離したまま。
                            // 敵が見えない間は残りを足を止める分より減らさず、見えたとたんに走りながら撃たないようにする
                            const bool canShoot = dist < 25.0f && clear;
                            if (!canShoot && b.fireCooldown < BOT_STOP_TICKS) b.fireCooldown = BOT_STOP_TICKS;
                            const bool stopping = canShoot && b.myAmmo > 0 && b.fireCooldown < BOT_STOP_TICKS;
                            if (stopping || (buttons & BTN_SHOOT))
                                buttons &= (uint8_t)~(BTN_FWD | BTN_BACK | BTN_LEFT | BTN_RIGHT);
                        }
                    }
                    else
                    {
                        buttons = (uint8_t)(b.rng & 0x0F);                    // 移動4方向
                        if ((b.rng & 0x300) == 0x300) buttons |= BTN_SHOOT;   // たまに射撃
                        yaw = (uint16_t)(b.rng >> 16);
                    }

                    ++b.tick;
                    // 改造のまね（M4d）：10秒に1回、ありえない値を入れる（重ねて送るので、続く3つのパケットに載る）
                    const bool odd = (b.tick % 600) == 300;
                    if (cheat.buttons && odd) buttons |= 0x80;
                    uint32_t view = 0;
                    if (cheat.oldView && b.lastServerTick > 40) view = (b.lastServerTick - 40) * VIEW_TICK_ONE;
                    else if (cheat.viewAhead && b.lastServerTick > 0) view = (b.lastServerTick + 20) * VIEW_TICK_ONE;
                    else if (honestView && b.lastServerTick > 0) view = b.lastServerTick * VIEW_TICK_ONE;   // 止まっている間はその tick のまま
                    b.histBtn[2] = b.histBtn[1]; b.histBtn[1] = b.histBtn[0]; b.histBtn[0] = buttons;
                    b.histYaw[2] = b.histYaw[1]; b.histYaw[1] = b.histYaw[0];
                    b.histYaw[0] = yaw;
                    b.histPitch[2] = b.histPitch[1]; b.histPitch[1] = b.histPitch[0];
                    b.histPitch[0] = (cheat.pitch && odd) ? 20000 : 0;
                    b.histView[2] = b.histView[1]; b.histView[1] = b.histView[0];
                    b.histView[0] = view;

                    PlayerInputPacket p{};
                    p.tick = b.tick;
                    p.bufferTicks = (cheat.buffer && odd) ? 12 : 2;
                    for (int k = 0; k < 3; ++k)
                    {
                        p.buttons[k] = b.histBtn[k];
                        p.yaw[k] = b.histYaw[k];
                        p.pitch[k] = b.histPitch[k];
                        p.viewTick[k] = b.histView[k];
                    }
                    SecureSend(b.gamePeer, b.gameChannel, &p, sizeof(p), ENET_PACKET_FLAG_UNSEQUENCED);   // 握手の前は送られない
                }
            }
        }

        // --- 進行状況の集計（毎ループ。バースト完了を正確に取るため）---
        int nQueued = 0, nMatched = 0, nFailed = 0;
        for (auto& b : bots)
        {
            if (b.state == St::Queued) ++nQueued;
            else if (b.state == St::Matched || b.state == St::GameConnecting || b.state == St::InGame
                || b.state == St::Resuming) ++nMatched;
            else if (b.state == St::Failed) ++nFailed;
        }
        if (burstDoneMs < 0.0 && nMatched >= count) burstDoneMs = NowMs();
        if (mode == Mode::Match && nMatched + nFailed >= count) break;

        // --- 1秒ごとの進捗 ---
        reportAccum += dt;
        reportAccum += dt;
        if (reportAccum >= 1000.0)
        {
            reportAccum = 0.0;
            printf("[LOAD] t=%.1fs spawned=%d queued=%d matched=%d failed=%d\n",
                NowMs() / 1000.0, spawned, nQueued, nMatched, nFailed);
            fflush(stdout);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    // --- 集計 ---
    std::vector<double> waits;
    int matched = 0, failed = 0;
    uint64_t gsTotal = 0;
    for (auto& b : bots)
    {
        if (b.tMatch > 0.0) { waits.push_back(b.tMatch - b.tJoin); ++matched; }
        if (b.state == St::Failed) ++failed;
        gsTotal += b.gsRecv;
    }
    std::sort(waits.begin(), waits.end());

    // 接続確立にかかった時間（enet_host_connect 発行 → CONNECT イベント）
    std::vector<double> conns;
    for (auto& b : bots)
        if (b.tJoin > 0.0) conns.push_back(b.tJoin - b.tSpawn);
    std::sort(conns.begin(), conns.end());

    printf("\n===== RESULT =====\n");
    printf("mode=%s count=%d\n", (mode == Mode::Match ? "match" : "game"), count);
    printf("matched : %d / %d (%.1f%%)  failed=%d\n",
        matched, count, count ? 100.0 * matched / count : 0.0, failed);
    if (!waits.empty())
        printf("queue wait ms : p50=%.1f p95=%.1f max=%.1f\n",
            Pct(waits, 0.50), Pct(waits, 0.95), waits.back());
    if (!conns.empty())
        printf("connect ms    : p50=%.1f p95=%.1f max=%.1f\n",
            Pct(conns, 0.50), Pct(conns, 0.95), conns.back());
    if (burstDoneMs > 0.0)
        printf("burst complete: %.1f ms (投入開始から全員マッチまで)\n", burstDoneMs);
    if (mode == Mode::Game)
    {
        // 1人あたりの GameState 受信レート。サーバーが60Hz配信を保てているかの直接指標
        double endMs = NowMs();
        std::vector<double> rates;
        for (auto& b : bots)
        {
            if (b.tInGame <= 0.0) continue;
            double sec = (endMs - b.tInGame) / 1000.0;
            if (sec > 1.0) rates.push_back(b.gsRecv / sec);
        }
        std::sort(rates.begin(), rates.end());
        printf("in-game bots  : %zu\n", rates.size());
        if (!rates.empty())
            printf("GameState/s   : min=%.1f p50=%.1f max=%.1f  (期待値 60)\n",
                rates.front(), Pct(rates, 0.50), rates.back());
    }
    // 引っ越し（N3）。始めた・戻った・3秒で諦めた回数と、戻るまでの時間・GameState が止まっていた長さ
    if (migStarted > 0 || rebinds > 0)
    {
        std::sort(migMs.begin(), migMs.end());
        std::sort(stallMs.begin(), stallMs.end());
        printf("migrate       : rebind=%d started=%d recovered=%d gave-up=%d\n", rebinds, migStarted, migRecovered, migGaveUp);
        if (!migMs.empty())
            printf("migrate ms    : p50=%.0f max=%.0f  (始めてから通信が戻るまで)\n", Pct(migMs, 0.50), migMs.back());
        if (!stallMs.empty())
            printf("stall ms      : p50=%.0f max=%.0f  (GameState が止まっていた長さ)\n", Pct(stallMs, 0.50), stallMs.back());
    }
    fflush(stdout);

    enet_host_destroy(mmHost);
    enet_host_destroy(gameHost);
    enet_deinitialize();
    return 0;
}