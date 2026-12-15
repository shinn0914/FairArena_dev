#pragma once
#include <cstdint>
#include <cstring>
#include"Net/Packets.h"
#include"Net/ClientStats.h"
#include"Link/MatchReport.h"
#include<deque>
#include <enet/enet.h>
#include "ServerPlayer.h"
#include"MapPatterns.h"
#include"Sim/MoveSim.h"
#include"Sim/WeaponSim.h"
#include"Net/GameMode.h"
#include<map>
#include<vector>
#include <memory>
#include "Rules/MatchRules.h"
#include "Fps/ShotJudge.h"
#include "Fps/Detector.h"
#include "Fps/MatchStats.h"
#include "Replay/ReplayWriter.h"

/**
 * @class GameSession
 * @brief 1試合分のゲーム状態を管理する。
 *        入力を受け取り、シム・当たり判定・送信を行う。
 *        試合の進め方（ラウンド・勝敗・出現地点）はルール（Rules/）に任せ、
 *        ルールからのお願い（MatchContext）を引き受ける。
 */
class GameSession : private MatchContext
{
public:
    /**
     * @brief コンストラクタ
     * @param mode  試合のモード。人数とチーム分けはここから決まる
     * @param peers 席ごとの ENetPeer。モードの人数分が埋まっていること
     */
    GameSession(GameMode mode, ENetPeer* const peers[MAX_PLAYERS]);

    /**
     * @brief ゲーム開始通知（GameStart パケット）を両クライアントに送信する。
     */
    void Start();

    /**
     * @brief 毎フレームの更新処理。GameState をブロードキャストする。
     * @param host ENetHost（パケット送信に使用）
     */
    void Update(ENetHost* host);

    /**
     * @brief パケット受信処理。PlayerInput / ShootInput を処理する。
     * @param peer  送信元ピア
     * @param packet 受信パケット（呼び出し元で destroy すること）
     */
    void OnReceive(ENetPeer* peer, ENetPacket* packet);

    /**
     * @brief クライアント切断時の処理。セッションを終了状態にする。
     * @param peer 切断したピア
     */
    void OnDisconnect(ENetPeer* peer);

    /**
     * @brief 指定ピアがこのセッションに属するか判定する。
     * @param peer 確認するピア
     * @return 属する場合 true
     */
    bool HasPeer(ENetPeer* peer) const;
    /// @brief このポインタが今どこかの席に座っているか。
    ///        ENet は切断のイベントを渡す前にピアを初期化するので、その時点で
    ///        connectID はもう 0 になっていて、突き合わせに使えるのはポインタだけ。
    ///        切断にはこれを、パケットには HasPeer を使う。
    bool OwnsPeerPointer(const ENetPeer* p) const
    {
        if (!p) return false;
        for (int i = 0; i < playerCount; ++i)
            if (peers[i] == p) return true;
        return false;
    }

    /**
     * @brief セッションが終了しているか返す。
     * @return 終了している場合 true
     */
    bool IsFinished() const;
    /// @brief そのスロットが切断中か。再接続の受け入れ判定に使う。
    bool IsSlotDropped(int slot) const { return dropped[slot]; }
    /// @brief そのスロットが試合から外れたか（検知で外した・自分で抜けた）。外れた人は戻れない（step2c）
    bool IsSlotOut(int slot) const { return out[SafeSlot(slot)] || left[SafeSlot(slot)]; }
    /// @brief 切断したスロットへピアを繋ぎ直して試合を再開する。
    void Reconnect(int slot, ENetPeer* newPeer);
    /// @brief 自分で試合から抜けた（LeaveMatch、または JoinSession の leave。版7）。席は戻れなくなり、
    ///        毎ラウンド倒れた扱いになる。試合はほかの人で決着がつくまで続ける
    void Leave(int slot, uint8_t reason);

    /// @brief 切断から試合を畳むまでの猶予(tick)。既定は30秒。
    ///        検証時は GameServer の --grace-ms で変更できる。
    ///        クライアントからは変更できない（運用者のみ）。
    static int graceTicksSetting;

    /// @brief 開発用のパケット（MapSelect / NetSim）を受け付けるか。
    ///        既定は受け付けない。GameServer の --allow-dev で受け付ける。
    ///        サーバーからは Debug 版と Release 版のクライアントを見分けられないので、
    ///        受け付けると、改造したクライアントが試合中に遮蔽の無いマップへ切り替えて
    ///        相手の隠れ場所を消せてしまう。--grace-ms と同じ考え方。
    static bool allowDevPackets;

    /// @brief 試合のマップを固定する（-1 は固定しない＝遮蔽のあるマップから選ぶ）。
    ///        GameServer の --map=N で決まり、--allow-dev と一緒のときだけ効く。
    ///        ボットの試験で遮蔽の無いマップ（0）に固定し、撃ち合いを必ず起こすため
    static int forcedPattern;

    /// @brief ATD を掛けるか。開発用の --atd=off（--allow-dev のときだけ）で止め、
    ///        あり・なしを同じ条件で比べる（step6 の計測用）
    static bool atdEnabled;

    /// @brief チートの検知のモード（M4）。GameServer の --detect=off|record|enforce。
    ///        既定は記録だけ（数えてログと管理ページに出す）。enforce は外す線を越えた人を試合から外す（M4e）
    static Detect::Mode detectMode;
    /// @brief リプレイを書くフォルダー（R1）。GameServer の --replay-dir。空なら書かない（--replay=off）
    static std::string replayDir;
    /// @brief このゲームサーバーのポート。リプレイの名前（sessionID_ポート.farp）に使う
    static uint16_t replayPort;


    /// @brief その tick の入力がキューに無く、前の入力を使い回した tick 数。
    ///        回線でどれだけ入力が失われているかを直接表す。
    ///        クライアントからは、1回ごとに位置の補正（リコンシリエーション）として見える。
    uint32_t GetStarveCount(int slot) const { return starveCount[SafeSlot(slot)]; }

    /// @brief その席のキューに溜まっている入力の数と、受け取った最新の tick が
    ///        これから消費する tick よりどれだけ先にあるか。
    ///        負の値は、サーバーがクライアントを追い越したということ。
    ///        そうなると、届く入力はすべて古すぎるとして捨てられる。
    uint32_t GetQueueSize(int slot) const { return (uint32_t)inputQueue[SafeSlot(slot)].size(); }
    int32_t  GetTickLag(int slot) const
    {
        int i = SafeSlot(slot);
        return (int32_t)((int64_t)lastRecvTick[i] - (int64_t)nextTick[i]);
    }
    /// @brief 遅れた入力を推測せずに待つため、その席を止めた tick 数と、
    ///        待ったことで今バッファに上乗せされている tick 数。
    uint32_t GetHoldCount(int slot) const { return holdCount[SafeSlot(slot)]; }
    uint32_t GetHoldDebt(int slot) const { return holdDebt[SafeSlot(slot)]; }

    /// @brief その席のクライアントが最後に送ってきた回線の数字（版6）。まだ届いていなければ false
    bool GetClientStats(int slot, ClientStatsValues& out) const
    {
        const int i = SafeSlot(slot);
        if (clientStatsAtMs[i] == 0.0) return false;
        out = clientStats[i];
        return true;
    }

    // --- 管理ページへの試合の報告（M3。ランクサーバーの 127.0.0.1:7791、版2）---
    /// @brief マッチメイカーが決めたセッション。作った直後に1回（報告の見分けに使う）
    void SetSessionId(uint64_t id) { sessionId = id; }
    /// @brief 席ごとの表示名（ゲストは空。B2c）。Start の前に呼ぶ。GameStart と ResumeSession の後に名前の一覧で送る
    void SetNames(const char(*n)[PLAYER_NAME_MAX]) { std::memcpy(names, n, sizeof(names)); }
    /// @brief 毎秒呼ぶ：試合の様子を詰め、要約の平均に使う値も積む（ランクサーバーにつながっていなくても呼ぶ）
    void SampleAdmin(AdminMatchLive& live);
    /// @brief 試合の要約を詰める（終わった試合を消す前に呼ぶ）
    void FillSummary(AdminMatchSummary& sum) const;
    /// @brief たまったつながりの出来事を取り出す（毎ループ）
    std::vector<AdminConnEvent> TakeConnEvents()
    {
        std::vector<AdminConnEvent> v;
        v.swap(connEvents);
        return v;
    }
    /// @brief たまった検知を取り出す（毎ループ。M4b）
    std::vector<AdminDetection> TakeDetections()
    {
        std::vector<AdminDetection> v;
        v.swap(detections);
        return v;
    }
    /// @brief 引っ越し（N3）で、その席の住所が変わった。stallMs は最後に届いてからの時間
    void NoteMigrate(int slot, uint32_t stallMs, bool ipChanged);

    // ---- 通信量（A1）----
    /// @brief 接続ごとに数えた届いた UDP の数と大きさ（GameServer の intercept が数える）を、今の接続の席へ移す。毎ループ呼ぶ
    void TakeUdpIn(ENetHost* host, std::vector<AdminTrafficCell>& udpIn);
    /// @brief 引っ越し（ENet の外の UDP）を、その席の通信量に数える。dir は 0 上り・1 下り
    void CountMigrate(int slot, int dir, size_t size);
    /// @brief 試合の終わりに、その席の通信量を詰める。その席が無ければ false
    bool FillTraffic(int slot, AdminSeatTraffic& t) const;
private:
    /// @brief 包んで送る（S）。送った分は、その接続の席の通信量に数える（A1）
    void SendTo(ENetPeer* peer, const void* data, size_t size, uint32_t flags);
    /// @brief 通信量（A1）：パケット1つを、種類（先頭の1バイト）ごとに数える。dir は 0 上り・1 下り
    void CountTraffic(int slot, int dir, const void* data, size_t size);
    /// @brief 通信量（A1）：席が決まる前に届く握手と JoinSession を、席に入った（戻った）ときに1回ずつ数える
    void CountJoin(int slot);

    /// @brief 計測の窓口に渡された席番号を配列の範囲に収める。範囲外は席0として扱う
    static int SafeSlot(int slot) { return (slot >= 0 && slot < MAX_PLAYERS) ? slot : 0; }

    GameMode mode;                  ///< 試合のモード
    int      playerCount;           ///< この試合の人数（モードで決まる）
    uint8_t  team[MAX_PLAYERS] = {};///< 席ごとのチーム番号（TeamOf で決める）
    std::unique_ptr<MatchRules> rules;   ///< 試合の進め方（ラウンド・勝敗・出現地点）

    // --- ルールからのお願い（MatchContext）。説明は Rules/MatchRules.h ---
    int     PlayerCount() const override { return playerCount; }
    uint8_t SlotTeam(int slot) const override { return team[slot]; }
    bool    IsAlive(int slot) const override { return players[slot].alive; }
    int     Hp(int slot) const override { return players[slot].hp; }
    bool    IsDropped(int slot) const override { return dropped[slot]; }
    bool    IsOut(int slot) const override { return out[slot]; }
    bool    IsLeft(int slot) const override { return left[slot]; }
    void    RespawnAll() override { ResetRound(); }
    void    QueueToAll(const void* data, size_t size) override;
    void    SendToAll(const void* data, size_t size) override;
    void    SendToPresent(const void* data, size_t size) override;
    void    FinishMatch(const GameEndPacket& result) override;
    void    CloseMatch() override;
    void    RoundEnded() override;

    /// @brief その接続が座っている席。どの席でもなければ -1
    int  SlotOf(const ENetPeer* p) const;
    /**
     * @brief 両プレイヤーの位置・HP を GameState パケットで送信する。
     * @param host ENetHost
     */
    void BroadcastGameState(ENetHost* host);

    /// @brief 距離ベースの交戦判定と Δ（速い側への遅延量）を更新する。
    void UpdateAdaptiveTimeDelay();

    ENetPeer* peers[MAX_PLAYERS] = {};   ///< 各クライアントのピア
    /// @brief 各ピアの connectID。ENet は ENetPeer を固定の配列から貸し出して使い回すので、
    ///        ポインタだけだと、たまたま同じ場所に入った別の接続と一致してしまう。
    uint32_t peerIds[MAX_PLAYERS] = {};

    /// @brief この接続がまだその席に座っているか。
    ///        ピアが初期化された後は、ポインタだけでは足りない。
    bool IsSamePeer(int slot, const ENetPeer* p) const
    {
        return p && peers[slot] == p && peerIds[slot] == p->connectID;
    }
    ServerPlayer players[MAX_PLAYERS]; ///< 各プレイヤーのサーバー状態
    bool         finished = false; ///< セッション終了フラグ
    bool dropped[MAX_PLAYERS] = {};  ///< スロットごとの切断状態
    int  graceTicks = 0;                 ///< 試合を止めている間の猶予の残り tick（ルールが止めると決めたとき）

    // 止めないときの切断（2対2の1人・4人戦、step2c）。いない人はそのラウンドは倒れた扱いにし、
    // 席は試合の終わりまで空けておく（版7。前は1人ずつ猶予を数えて、切れたら外していた）
    bool out[MAX_PLAYERS] = {};          ///< 検知で試合から外した。戻れないし、出現もしない
    bool left[MAX_PLAYERS] = {};         ///< 自分で抜けた（版7）。戻れない。出現はするが、いないので毎ラウンド倒れる
    /// @brief その席の入力の流れを、次に届いたものから組み直す（復帰・止めていたのを解いたとき）
    void RestartInputs(int i);
    /// @brief その席の接続の変化（PCONN_*）を、つながっているほかの人へ知らせる（キルログと得点の印に出す。A2）
    void SendPlayerConn(int slot, uint8_t state);
    /// @brief 名前の一覧（PlayerNames）をその人へ送る（B2c）
    void SendNames(ENetPeer* peer);
    /// @brief GameStart・ResumeSession で知らせる猶予。2対2・4人戦は GRACE_UNTIL_END（試合が終わるまで、版7）
    uint32_t GraceMsForClient() const
    {
        return KeepsSeatUntilEnd(mode) ? GRACE_UNTIL_END : (uint32_t)(graceTicksSetting * 1000 / 60);
    }
    /// @brief いない人を倒れた扱いにする。止めていない間は毎 tick 呼ぶ
    ///        （ラウンドの始めに戻された人も、ここで倒れる）。倒れた人がいれば true
    bool DownAbsentPlayers();

    /// @brief 試合全体で使える猶予の合計を、1回の切断の猶予の何倍にするか。
    ///        止まるたびにこの残高から差し引くので、交互に切断を繰り返しても
    ///        試合をいつまでも止めておくことはできない。
    static constexpr int GRACE_BUDGET_MULT = 2;
    int graceBudgetTicks = graceTicksSetting * GRACE_BUDGET_MULT;
    /// @brief 2対2・4人戦で全員いなくなったときに待つ時間を、1回の切断の猶予の何倍にするか（45秒 × 4 ＝ 3分）。
    ///        展示の PC のようにボットも同じ PC で動かしていると、回線が落ちたときに全員が一緒に切れる
    static constexpr int ALL_GONE_GRACE_MULT = 4;
    /// @brief つながっている人が1人でもいるか（切断中・自分で抜けた人は数えない）
    bool AnyonePresent() const
    {
        for (int i = 0; i < playerCount; ++i)
            if (!dropped[i]) return true;
        return false;
    }

    uint8_t firedFlag[MAX_PLAYERS] = {};   ///< 次の配信までに発砲したか。0 は撃っていない、撃ったら 1＋リコイルの進み

    // Adaptive Time Delay：交戦中の敵より回線が速い人へ送るもの（GameState など）を遅らせる。
    // step6 で4人向けに作り直した。交戦は敵どうしの2人1組ごとに判定し、
    // 1人ずつ「自分より遅い交戦相手との差」の最大だけ遅らせる
    double atdDelayMs[MAX_PLAYERS] = {};   ///< 今の遅延(ms)。目標へ少しずつ近づける
    int    atdMatchTo[MAX_PLAYERS] = { -1, -1, -1, -1 };   ///< 遅延を合わせている相手の席（-1 は無し）
    /// @brief 2人の交戦が続く残り時間(ms)。[a][b] と [b][a] は同じ値。0 なら交戦していない
    double engageMs[MAX_PLAYERS][MAX_PLAYERS] = {};
    /// @brief a と b が交戦しているか（残り時間が残っている）
    bool Engaged(int a, int b) const { return engageMs[a][b] > 0.0; }
    /// @brief a と b が「見えている」か：どちらかが相手を視野に入れていて、目の高さの視線が通っている。
    ///        今の位置と、2人とも今の速さで ENGAGE_LOOKAHEAD_S 進んだ位置の、どちらかで見えれば true
    bool Sees(int a, int b) const;
    /// @brief from の向き（yaw）から見て、to が視野（左右 ENGAGE_FOV_HALF_DEG 度）に入っているか
    bool InView(int from, float fx, float fz, float tx, float tz) const;
    /// @brief 弾が当たった。2人の交戦を ENGAGE_HIT_HOLD_MS は続ける（出入りの多い撃ち合いで遅延を揺らさない）
    void HoldEngageOnHit(int shooter, int target);

    // --- ATD の計測（step6b）。毎 tick 数えて、試合の終わりに [ATDSTAT] としてログへ出す ---
    uint32_t statTicks = 0;                                ///< 数えた tick 数
    double   statDownSum[MAX_PLAYERS] = {};                ///< 下りの片道の遅延（ATD の前）の合計(ms)
    uint32_t statEngagedTicks[MAX_PLAYERS] = {};           ///< 誰かと交戦していた tick 数
    double   statDelaySum[MAX_PLAYERS] = {};               ///< 交戦中の ATD の遅延の合計(ms)
    uint32_t statPairTicks[MAX_PLAYERS][MAX_PLAYERS] = {}; ///< 2人が交戦していた tick 数（[a][b] は a<b だけ使う）
    double   statRawDiffSum[MAX_PLAYERS][MAX_PLAYERS] = {};  ///< 交戦中の、ATD の前の下りの遅延の差の合計(ms)
    double   statEffDiffSum[MAX_PLAYERS][MAX_PLAYERS] = {};  ///< 交戦中の、ATD の後の実効の遅延の差の合計(ms)
    int      statKills[MAX_PLAYERS] = {};                  ///< 倒した数
    int      statDeaths[MAX_PLAYERS] = {};                 ///< 倒された数
    MatchStats stats;   ///< 1人ずつの成績（B2d-1）。要約の後ろに付けてランクサーバーへ送る
    /// @brief 抜けた・切れた・外れたときの、いちばん多いチームの得点と消化したラウンドを成績に残す
    void NoteGone(int slot);

    // --- リプレイ（R1）。試合中に書き、終わったら名前を付け直す ---
    ReplayWriter replay;
    double replayStartMs = 0.0;   ///< 書き始めた時刻（記録の ms の基準）
    /// @brief 書き始める（Start で、マップと名前より先に）
    void OpenReplay();
    /// @brief 今の記録の時刻（試合の始まりからの ms と、シムの tick）
    Replay::Stamp ReplayNow() const;
    /// @brief 全員に配ったパケットを残す
    void ReplayPacket(const void* data, size_t size);
    /// @brief 毎 tick の全員の見た目と、サーバーだけが知る入力を残す（BroadcastGameState で）
    void RecordTick(const GameStatePacket& s);
    /// @brief 終わりを書いて閉じる（CloseMatch で）
    void CloseReplay();
    /// @brief この tick の分を数える（UpdateAdaptiveTimeDelay の最後で呼ぶ）
    void CountAtdStats();
    /// @brief 試合全体の集計をログへ出す（FinishMatch で呼ぶ）
    void PrintAtdStats() const;

    // --- チートの検知（M4）---
    Detect::Seat detect[MAX_PLAYERS];   ///< 席ごとの検知の記録（試合ごと）
    bool speedHold = false;              ///< 時間の改造を見る時計を止めているか（ラウンドの合間・試合を止めている間）
    bool    kickPending[MAX_PLAYERS] = {};   ///< enforce で外す線を越えた。次の Update の頭で外す（M4e）
    uint8_t kickReason[MAX_PLAYERS] = {};    ///< 送る KickedPacket の理由（KICK_INVALID_INPUT・KICK_REPEATED）
    bool    kicked[MAX_PLAYERS] = {};        ///< 検知で外した（要約の終わり方に残す）
    /// @brief 外す線を越えた人を外す。Kicked を送って切り、猶予切れと同じく試合から外す（戻れない）
    void ApplyKicks();
    /// @brief 検知を1回数える。種類ごとに最初の数回だけログに出し、外す線を越えたら1回だけ残す
    void NoteDetect(int slot, Detect::Kind kind, const std::string& detail);
    /// @brief 試合全体の検知の数をログへ出す（FinishMatch で呼ぶ）
    void PrintDetectStats() const;

    /// @brief 1人のプレイヤーへ下りで送る途中のパケット。sendAtMs まで持っておく。
    ///        試合中に送るものはすべて順番どおりにここを通るので、NetSim と ATD は
    ///        ヒット結果とラウンド終了を GameState とまったく同じだけ遅らせる。
    ///        ヒット結果は、必ずその tick の GameState より先にクライアントへ届く。
    struct DelayedPacket
    {
        uint8_t  data[sizeof(GameStatePacket)];   ///< この経路で送るうち、いちばん大きいパケットの大きさ
        uint16_t size;
        uint32_t flags;                           ///< ENet のパケットのフラグ
        double   sendAtMs;
    };
    std::deque<DelayedPacket> delayQueue[MAX_PLAYERS];
    /// @brief 1人分のパケットを、今の下りの遅延（速い側には ATD、それに NetSim の
    ///        遅延と揺れ）の後ろに並べる。
    void QueueDown(int i, const void* data, size_t size, uint32_t flags, double nowMs);
    /// @brief 送る時刻が来たパケットを送る（everything なら全部）。
    ///        ラウンドの合間も含めて、毎 tick 呼ぶ。
    void FlushDown(double nowMs, bool everything = false);

    static constexpr double ATD_MAX_MS = 50.0;       ///< Δ上限。人が気づきにくい範囲に収める（step6。0.1秒で上限まで＝その間の相手は半分の速さ）
    static constexpr double ATD_RAMP_MS = 100.0;       ///< ramp所要時間
    // 交戦の基準（step6 で決めた）。距離では区切らない（弾は距離で弱くならず、どこからでも撃ち合える）
    static constexpr float  ENGAGE_FOV_HALF_DEG = 50.0f;  ///< 視野の半分の角度（16:9 の画面の左右の端くらい）
    static constexpr float  ENGAGE_LOOKAHEAD_S = 0.15f;   ///< 見える少し前から入るための先読み(s)。全力で 1.5m
    static constexpr double ENGAGE_HOLD_MS = 1000.0;      ///< 見えなくなってから交戦を続ける時間(ms)
    static constexpr double ENGAGE_HIT_HOLD_MS = 3000.0;  ///< 2人の間で弾が当たってから交戦を続ける時間(ms)


    // NetSim（デバッグ用）：指定したプレイヤーの回線を、上りと下りで別々に悪くする。
    // どの値も1か所でだけ掛けるので、遅延を二重に数えることはない。
    // 下りは RewindRttMs と DownLatencyMs に、上りは RewindRttMs にだけ入る。
    float simDownLatencyMs[MAX_PLAYERS] = {};
    float simDownJitterMs[MAX_PLAYERS] = {};
    float simDownLossPct[MAX_PLAYERS] = {};
    float simUpLatencyMs[MAX_PLAYERS] = {};
    float simUpJitterMs[MAX_PLAYERS] = {};
    float simUpLossPct[MAX_PLAYERS] = {};

    /// @brief 上りの NetSim が releaseAtMs まで止めている入力。
    struct DelayedInput { PlayerInputPacket pkt; double releaseAtMs; };
    std::deque<DelayedInput> inDelayQueue[MAX_PLAYERS];

    uint32_t starveCount[MAX_PLAYERS] = {};
    /// @brief 上りのパケットのロス(%)。VALORANT の Outgoing Packet Loss と同じ意味（H2）。
    ///        クライアントは1 tick に1つ入力を送るので、届いた tick の飛びを抜けたパケットとして数える。
    ///        GameState に載せてクライアントの回線の表示に使う
    uint8_t  outLossPct[MAX_PLAYERS] = {};
    uint32_t outLastTick[MAX_PLAYERS] = {};   ///< 数えた中でいちばん新しい tick（0 は数え直し）
    int      outRecv[MAX_PLAYERS] = {};       ///< 窓の中で届いた数
    int      outLost[MAX_PLAYERS] = {};       ///< 窓の中で抜けた数
    static constexpr int      OUT_LOSS_WINDOW = 60;       ///< 約1秒ぶんのパケットで割合を出す
    static constexpr uint32_t OUT_LOSS_RESET_TICKS = 60;  ///< これより大きく飛んだ・戻ったら数え直す（ラウンドの開始・復帰）
    uint32_t lastRecvTick[MAX_PLAYERS] = {};  ///< 各席から届いた最新の tick 番号
    uint32_t starveRun[MAX_PLAYERS] = {};   ///< 席ごとの、入力が無かった tick の連続回数
    /// @brief ここまで長く入力が無いのは、パケットがいくつか失われたのではなく、
    ///        tick の番号が食い違ったということ。次に届いたものから組み直す。
    static constexpr uint32_t STARVE_RESYNC_TICKS = 60;
    /// @brief 受け取った最新の入力より何 tick 先まで進んだら、追い越しとみなすか。
    ///        入力が無い最初の tick では、遅れたパケットと追い越しは区別がつかない。
    ///        差が開いたままになるのは追い越しのときだけ。
    ///        15 tick はクライアントの 250ms の上限に合わせている。
    static constexpr uint32_t OVERRUN_TICKS = 15;


    // --- 入力バッファの伸び縮み：遅れた入力は待ち、落ち着いたら縮める ---
    uint32_t holdDebt[MAX_PLAYERS] = {};        ///< 待ったことで後ろへずれた tick の正味の数。上限は MAX_HOLD_DEBT
    uint32_t holdRun[MAX_PLAYERS] = {};         ///< 1つの遅れた入力を待った連続回数
    uint32_t lateRun[MAX_PLAYERS] = {};         ///< 丸ごと遅すぎたパケットの連続数
    uint32_t holdCount[MAX_PLAYERS] = {};       ///< 待った回数の合計（STAT）
    uint32_t shrinkCount[MAX_PLAYERS] = {};     ///< 縮めた回数の合計（試合のまとめ）
    uint32_t payback[MAX_PLAYERS] = {};         ///< まとめて返す待ちの数。その詰まりは結局推測で抜けたので、待った分は役に立っていない
    uint32_t paybackCount[MAX_PLAYERS] = {};    ///< そうやって返した tick の合計（試合のまとめ）
    bool     stallGuessed[MAX_PLAYERS] = {}; ///< 今の詰まりで、もう推測を使った
    uint32_t qMinWindow[MAX_PLAYERS] = {}; ///< この窓の間に見たキューの最小の長さ
    uint32_t windowTicks[MAX_PLAYERS] = {};
    bool     shrinkPending[MAX_PLAYERS] = {};
    /// @brief 入力バッファが覚えたことを忘れる。キューが動き出すときに呼ぶ
    ///        （組み直しはすべてそこを通るため）。
    void ResetAdaptiveBuffer(int i);

    // --- 推測の採点：推測した tick を、遅れて届いた本物の入力と比べる ---
    uint32_t recvAimTick[MAX_PLAYERS] = {};     ///< 届いた最新のパケットの tick
    Angle16  recvYaw[MAX_PLAYERS][2] = {};            ///< その向き。[0] = recvAimTick、[1] = その1つ前の tick
    struct GuessEntry
    {
        uint32_t tick = 0;
        SimInput used{};           ///< シムが実際に使った入力。射撃は外し、向きは延ばしたもの
        uint8_t  reuseButtons = 0; ///< 前の入力のボタン（射撃も含む）
        Angle16  holdYaw = 0;      ///< 裏の推測：前の入力の向きをそのまま使ったもの
        bool     judged = true;    ///< 推測を書き込むまでは採点するものが無い
    };
    static constexpr uint32_t GUESS_LOG = 64;
    GuessEntry guessLog[MAX_PLAYERS][GUESS_LOG];
    struct GuessStats
    {
        uint32_t judged = 0;
        uint32_t moveMiss = 0;        ///< 移動かジャンプが違った
        uint32_t fireMissMasked = 0;  ///< 本人は撃っていたのに、推測では射撃を外していた
        uint32_t fireMissReuse = 0;   ///< 射撃も使い回していたら外れていた
        uint32_t aimMissHold = 0;     ///< 向きをそのまま使った推測が1度より大きくずれた
        uint32_t aimMissExtrap = 0;   ///< 向きを延ばした推測が1度より大きくずれた
        uint64_t aimErrHold = 0;      ///< 誤差の絶対値の合計（Angle16 の単位）
        uint64_t aimErrExtrap = 0;
    };
    GuessStats guessStats[MAX_PLAYERS];
    static constexpr int AIM_MISS_UNITS = 182;   ///< Angle16 での1度
    /// @brief 推測した tick の向き。最新のパケットの回る速さのまま延ばす（先は最大
    ///        MAX_HOLD_TICKS まで）。EC2 では、向きを止めておくより誤差が半分だった。
    Angle16 ExtrapolateYaw(int i, uint32_t tick) const;
    /// @brief 推測した tick を覚えておき、後で本物の入力と採点できるようにする。
    void RecordGuess(int i, uint32_t tick, const SimInput& used, uint8_t reuseButtons,
        Angle16 holdYaw);
    /// @brief その tick の本物の入力が遅れて届いたら、推測を採点する。
    void JudgeGuess(int i, uint32_t tick, const SimInput& real);

    /// @brief ATD を掛ける前の、下りの片道の遅延(ms)：実測の RTT/2 + 模擬の下りの遅延。
    ///        ATD 自身の入力なので、ATD も上りも含めない（ATD は下りの遅延の差で動く設計）。
    double DownLatencyMs(int i) const;
    /// @brief 撃った人が見ていたものが、どれだけ遅れているか(ms)：実測の RTT + 模擬の
    ///        下りと上りの遅延 + その人への ATD の遅延。ラグ補償に使う。
    double RewindRttMs(int i) const;

    uint8_t activePattern = 0;
    std::vector<AABB> mapObstacles;   ///< LoS用（AABBはServerPlayer.hのもの）
    void ApplyMapPattern(uint8_t id);
    void BroadcastMapData();
    /// @brief (ox,oy,oz) から (ex,ey,ez) への線が障害物で遮られるか（交戦の判定に使う）
    bool RayBlocked(float ox, float oy, float oz, float ex, float ey, float ez) const;

    /// @brief 1 tick の中で撃たれた1発。判定は全員の移動と射撃がそろってから、まとめて行う（step2b）。
    ///        1 tick に入力を2つ進めることがあるので、撃ったときの値は人ごとの変数ではなく、ここに控える
    struct PendingShot
    {
        int      shooter = 0;
        FxVec3   eye{};           ///< 撃った瞬間の目の位置（権威を持つ位置 + 目の高さ）
        FxVec3   dir{};           ///< 射撃の向き（長さ1）
        uint8_t  weaponId = 0;
        uint32_t fireTick = 0;    ///< 撃った人の tick。HitResult でクライアントへ返す
        uint32_t viewTick = 0;    ///< 撃ったときに画面に出していた tick（1/256 tick 単位、0 は申告なし）
        double   viewLag = 0.0;   ///< 撃ったときまでに画面が止まっていた長さ（tick、Detect::ViewLag）
        uint32_t queueWait = 0;   ///< その入力がキューで待った tick 数
    };
    /// @brief 1 tick に撃たれうる弾の最大数（1人が1 tick に進める入力は最大2つ）
    static constexpr int MAX_SHOTS_PER_TICK = MAX_PLAYERS * 2;
    /// @brief この tick の弾をまとめて判定する。当たる相手は tick の始めの生死で探し、
    ///        HP は全部の弾を見てからまとめて減らす。同じ tick に撃ち合えば相討ちになる
    void ResolveShots(const PendingShot* shots, int count);
    /// @brief 1発の弾をラグ補償して、当たる相手を探す（HP はまだ減らさない）
    ShotHit FindShotTarget(const PendingShot& shot);

    // --- サーバー側の決定論シミュレーション（段階3） ---
    SimState simState[MAX_PLAYERS];                       ///< 権威を持つ動きの状態
    SimWorld simWorld;                          ///< 固定小数点の動かない世界
    /// @brief 受け取った入力と、サーバーに届いた時刻(serverSimTick)。
    ///        ラグ補償で「どれだけ前に撃たれた入力か」を知るために到着時刻を持つ。
    struct QueuedInput
    {
        SimInput in;
        uint32_t arrivalTick;
        uint32_t viewTick;      ///< クライアントが画面に出していた tick（1/256 tick 単位、0 は申告なし）
    };
    std::map<uint32_t, QueuedInput> inputQueue[MAX_PLAYERS]; ///< tick → 入力（キーで重複を除く）
    SimInput lastInput[MAX_PLAYERS];                      ///< キューが空のときに使い回す
    uint32_t nextTick[MAX_PLAYERS] = {};            ///< 次に消費する tick
    bool     simStarted[MAX_PLAYERS] = {};  ///< キューが溜まるまでは false
    uint32_t lastAppliedTick[MAX_PLAYERS] = {};     ///< GameState で知らせる

    double simAccumMs = 0.0;    ///< 60Hz の積算（サーバーのループは 60Hz ではない）
    double lastUpdateMs = 0.0;

    static constexpr double TICK_MS = 1000.0 / 60.0;
    static constexpr size_t QUEUE_TARGET = 2;      ///< 始める前にこの数だけ溜める
    /// @brief 1つの遅れた入力を待つ最長の時間。詰まり1回ごとに数えるので、
    ///        遅延が一段増えた直後に揺れが来ても、満額まで待てる。
    ///        それより長い詰まりは推測で抜ける。6 tick = 100ms。
    static constexpr uint32_t MAX_HOLD_TICKS = 6;
    /// @brief 推測に切り替えるまでに、待つことで上乗せしてよい合計。
    ///        1回ごとの上限だけでは足りない。EC2 で、パケットが途切れ途切れにしか届かない
    ///        回線では詰まりが毎回短く済み、待ちが 70 tick（1.2秒）まで積み上がった。
    ///        組み直すたびに 0 に戻るので、遅延が一段増えても使い切ったままにはならない。
    ///        12 tick = 200ms。
    static constexpr uint32_t MAX_HOLD_DEBT = 12;
    /// @brief パケットは届き続けているのに、どれも丸ごと、シムしている tick より古い。
    ///        サーバーが入力の流れより先に出てしまっている。詰まりの間は何も届かないので、
    ///        詰まりがこう見えることはない。
    static constexpr uint32_t LATE_RESYNC_PACKETS = 3;
    /// @brief この tick 数の間ずっとキューが2未満にならなければ、
    ///        バッファの1 tick は一度も要らなかったので、返してよい。
    static constexpr uint32_t SHRINK_WINDOW_TICKS = 60;
    static constexpr int    BURST_MAX = 12;        ///< 追いつき用の貯金の上限（=200ms）。一時的に速く進むのはよいが、続けると実時間と同じ速さになる
    /// @brief ここまで深いキューは、揺れを吸収するバッファではなく古い溜まり。
    ///        待つ処理がバッファを揺れに必要な深さに保つので、これを超えた分は詰まりの後に
    ///        まとめて届いたもの。1秒に1 tick ずつ吸い出していたら、EC2 で 380ms の余分な
    ///        入力遅延が20秒続いた。18 tick = 300ms。ローカルで 80ms の揺れを掛けたときの 12 より上。
    static constexpr size_t QUEUE_RESYNC = 18;
    uint32_t gameStateSeq[MAX_PLAYERS] = {};   ///< 席ごとのパケットの連番（以前は1つだけだった）

    uint32_t     serverSimTick = 0;   ///< サーバー全体のシムの tick（ラグ補償の鍵）
    WeaponState  weapon[MAX_PLAYERS];           ///< 権威を持つ武器の状態
    int          tickBudget[MAX_PLAYERS] = {}; ///< 速度の検証：実時間ぶん進めてよい貯金
    uint16_t     bufferTicks[MAX_PLAYERS] = {}; ///< 各クライアントの補間の遅れ（tick）

    uint32_t     viewTick[MAX_PLAYERS] = {};    ///< 最後に使った入力の、画面に出していた tick（1/256 tick 単位、0 は申告なし）
    /// @brief 撃った人ごとのラグ補償の記録：申告された tick を何回使ったか、
    ///        以前の推定とどれだけ離れていたか。
    struct ViewStats
    {
        uint32_t shots = 0;      ///< 判定した射撃の数
        uint32_t declared = 0;   ///< そのうち、申告された tick まで巻き戻した数
        uint32_t clamped = 0;    ///< 申告値を信用する範囲へ引き戻した数
        double   sumDiff = 0.0;  ///< （申告 − 推定）の巻き戻しの合計（tick）
        double   sumAbs = 0.0;   ///< |申告 − 推定| の合計
    };
    ViewStats viewStats[MAX_PLAYERS];

    uint32_t     queueWait[MAX_PLAYERS] = {};   ///< 直近に消費した入力がキューで待った tick 数

    // --- クライアントが送ってくる回線の数字（版6）。管理ページに出すだけで、判定には使わない ---
    ClientStatsValues clientStats[MAX_PLAYERS];
    double            clientStatsAtMs[MAX_PLAYERS] = {};   ///< 最後に受けた時刻（0 はまだ）。CLIENT_STATS_MIN_GAP_MS より早い分は捨てる

    // --- 管理ページへの試合の報告（M3）---
    uint64_t sessionId = 0;
    char names[MAX_PLAYERS][PLAYER_NAME_MAX] = {};   ///< 席ごとの表示名（ゲストは空。B2c）
    int64_t  startedUnixMs = 0;            ///< 試合が始まった時刻（Start で入れる）
    int64_t  endedUnixMs = 0;              ///< 閉じた時刻（CloseMatch で入れる）
    uint8_t  endHint = END_SCORE;          ///< 次に試合が終わったときの理由。ルールを呼ぶ前に入れる
    uint8_t  endReason = END_CLOSED;
    uint8_t  winnerTeam = WINNER_NONE;
    bool     resultSet = false;            ///< FinishMatch で勝ちが決まった
    MatchReport::SeatAccum seatAccum[MAX_PLAYERS];   ///< 毎秒の値の積み上げ（要約の平均と最大）
    uint16_t drops[MAX_PLAYERS] = {};       ///< 切れた回数
    uint16_t reconnects[MAX_PLAYERS] = {};  ///< 戻った回数
    uint16_t migrations[MAX_PLAYERS] = {};  ///< 引っ越しの回数
    uint32_t stallMaxMs[MAX_PLAYERS] = {};  ///< 引っ越しで止まっていた長さの最大
    double   dropAtMs[MAX_PLAYERS] = {};    ///< 切れた時刻（戻るまでの長さを出す）
    uint32_t rewindHist[MAX_PLAYERS][ADMIN_REWIND_BUCKETS] = {};   ///< 判定した射撃の巻き戻しの量の分かれ方
    uint32_t sampleStarve[MAX_PLAYERS] = {};   ///< 前の SampleAdmin のときの推測の数（毎秒の差を出す）
    uint32_t sampleHold[MAX_PLAYERS] = {};     ///< 同じく待ちの数
    uint8_t  everFlags[MAX_PLAYERS] = {};      ///< 試合中に一度でも立った印（ボット・中継・127.0.0.1）
    std::vector<AdminConnEvent> connEvents;    ///< まだ取り出していないつながりの出来事
    std::vector<AdminDetection> detections;    ///< まだ取り出していない検知（M4b）
    AdminSeatTraffic traffic[MAX_PLAYERS] = {};   ///< 席ごとの通信量（A1）
    /// @brief つながりの出来事を足す（取り出されないまま溜まりすぎたら、古い物から捨てる）
    void AddConnEvent(int slot, uint8_t kind, uint8_t flags, uint32_t valueMs);
    /// @brief その席の今の印（SEAT_BOT・SEAT_RELAY・SEAT_LOOPBACK・SEAT_STATS）
    uint8_t SeatFlags(int slot) const;

    static constexpr uint32_t MAX_REWIND_TICKS = 60;  ///< 巻き戻しの上限(1秒)。履歴は128tickある

    /// @brief 全員を、ちょうど 60Hz の1 tick 分進める。
    void TickSim();
    /// @brief 入力を、今届いたものとして登録する：届いた最新の tick、クライアントの
    ///        補間の遅れ、重ねて送られる3つの tick。直接届いた分と上りの NetSim の分で
    ///        共通にして、どちらも同じように数える。
    void ApplyPlayerInput(int senderID, const PlayerInputPacket& pkt);
    /// @brief 届いた入力のパケットの tick から、上りのパケットのロスを数える（H2）
    void CountOutgoingLoss(int i, uint32_t tick);
    /// @brief 上りで遅らせている入力のうち、解放の時刻が来たものをすべて渡す。
    void DrainUplink(double nowMs);
    /// @brief シムの状態と入力のキューを、ラウンドの出現地点に戻す。
    void ResetRound();
};