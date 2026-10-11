#pragma once
#include <cstdint>
#include"Net/Packets.h"
#include<deque>
#include <enet/enet.h>
#include "ServerPlayer.h"
#include"MapPatterns.h"
#include"Sim/MoveSim.h"
#include"Sim/WeaponSim.h"
#include<map>
#include<vector>

/**
 * @class GameSession
 * @brief 1試合分のゲーム状態を管理する。
 *        2クライアントの入力を受け取り、当たり判定・勝敗判定を行う。
 */
class GameSession
{
public:
    /**
     * @brief コンストラクタ
     * @param p0 プレイヤー0 の ENetPeer
     * @param p1 プレイヤー1 の ENetPeer
     */
    GameSession(ENetPeer* p0, ENetPeer* p1);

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
    /// @brief Does this pointer currently sit in one of the slots?
    ///        ENet resets a peer before handing out the disconnect event, so
    ///        connectID is already 0 by then and the pointer is all that is
    ///        left to match on. Use this for disconnects; HasPeer for packets.
    bool OwnsPeerPointer(const ENetPeer* p) const
    {
        return p && (peers[0] == p || peers[1] == p);
    }

    /**
     * @brief セッションが終了しているか返す。
     * @return 終了している場合 true
     */
    bool IsFinished() const;
    /// @brief そのスロットが切断中か。再接続の受け入れ判定に使う。
    bool IsSlotDropped(int slot) const { return dropped[slot]; }
    /// @brief 切断したスロットへピアを繋ぎ直して試合を再開する。
    void Reconnect(int slot, ENetPeer* newPeer);

    /// @brief 切断から試合を畳むまでの猶予(tick)。既定は30秒。
    ///        検証時は GameServer の --grace-ms で変更できる。
    ///        クライアントからは変更できない（運用者のみ）。
    static int graceTicksSetting;

    /// @brief Accept the development packets (MapSelect / NetSim)?
    ///        Off by default; GameServer --allow-dev turns it on.
    ///        The server cannot tell a Debug client from a Release one, so a
    ///        modified client could otherwise switch to the empty map mid match
    ///        and strip the opponent's cover. Same reasoning as --grace-ms.
    static bool allowDevPackets;

    /// @brief Ticks where the queue held nothing for the tick and the previous
    ///        input was reused. A direct measure of how much input the network
    ///        is losing; the client sees each one as a reconcile correction.
    uint32_t GetStarveCount(int slot) const { return starveCount[slot & 1]; }

    /// @brief Pending inputs for the slot, and how far the newest tick we have
    ///        received runs ahead of the one we are about to consume.
    ///        Negative lag means the server has overrun the client, after which
    ///        every arrival is discarded as too old.
    uint32_t GetQueueSize(int slot) const { return (uint32_t)inputQueue[slot & 1].size(); }
    int32_t  GetTickLag(int slot) const
    {
        int i = slot & 1;
        return (int32_t)((int64_t)lastRecvTick[i] - (int64_t)nextTick[i]);
    }
    /// @brief Ticks the slot was held back to wait for a late input instead of
    ///        guessing it, and how many ticks of buffer the holds add right now.
    uint32_t GetHoldCount(int slot) const { return holdCount[slot & 1]; }
    uint32_t GetHoldDebt(int slot) const { return holdDebt[slot & 1]; }
private:
    /**
     * @brief 両プレイヤーの位置・HP を GameState パケットで送信する。
     * @param host ENetHost
     */
    void BroadcastGameState(ENetHost* host);

    /// @brief 距離ベースの交戦判定と Δ（速い側への遅延量）を更新する。
    void UpdateAdaptiveTimeDelay();

    ENetPeer* peers[2];   ///< 各クライアントのピア
    /// @brief connectID of each peer. ENet hands out ENetPeer structs from a
    ///        fixed array and reuses them, so a bare pointer can match a
    ///        different connection that happened to land in the same slot.
    uint32_t peerIds[2] = { 0, 0 };

    /// @brief Does this connection still occupy the slot?
    ///        The pointer alone is not enough once a peer has been reset.
    bool IsSamePeer(int slot, const ENetPeer* p) const
    {
        return p && peers[slot] == p && peerIds[slot] == p->connectID;
    }
    ServerPlayer players[2]; ///< 各プレイヤーのサーバー状態
    bool         finished = false; ///< セッション終了フラグ
    bool dropped[2] = { false, false };  ///< スロットごとの切断状態
    int  graceTicks = 0;                 ///< 猶予の残り tick。落ちている間だけ減る

    /// @brief How much grace the whole match may spend, as a multiple of one
    ///        drop's grace. Each pause is carved out of this budget, so
    ///        alternating disconnects can no longer stall a match for ever.
    static constexpr int GRACE_BUDGET_MULT = 2;
    int graceBudgetTicks = graceTicksSetting * GRACE_BUDGET_MULT;



    /// ラウンド情報
    int p0Rounds = 0;
    int p1Rounds = 0;
    bool inInterval = false;
    static constexpr int MAX_ROUNDS = 5;
    static constexpr int MAX_ROUNDS_PLAYED = 9;  ///< hard cap: repeated draws must not stall the match
    static constexpr int ROUND_TICKS = 3600;     ///< 60s at 60Hz
    int roundTicks = ROUND_TICKS;                ///< remaining round time in ticks
    int roundsPlayed = 0;                        ///< rounds finished, draws included

    bool firedFlag[2] = { false, false };   ///< 次の配信までに発砲したか

    // Adaptive Time Delay（案A：速い側へ送る GameState を遅延）
    double atdDeltaMs = 0.0;        ///< 現在のΔ(ms、速い側に付与)
    bool   interacting = false;     ///< 交戦中フラグ（ヒステリシス反映）
    double interactTimerMs = 0.0;   ///< 交戦解除の猶予タイマー(ms)
    int    fasterID = 0;            ///< 速い側(RTT小)のID

    /// @brief A packet on its way down to one player, held until sendAtMs.
    ///        Everything the match sends during play goes through here in
    ///        order, so NetSim and ATD delay hit results and round ends exactly
    ///        as they delay GameState, and a hit result always reaches the
    ///        client before the GameState of its tick.
    struct DelayedPacket
    {
        uint8_t  data[sizeof(GameStatePacket)];   ///< the largest packet sent this way
        uint16_t size;
        uint32_t flags;                           ///< ENet packet flags
        double   sendAtMs;
    };
    std::deque<DelayedPacket> delayQueue[2];
    /// @brief Queue a packet for one player behind the current down-link delay
    ///        (ATD on the faster side, plus NetSim latency and jitter).
    void QueueDown(int i, const void* data, size_t size, uint32_t flags, double nowMs);
    /// @brief Send the queued packets whose time has come, or all of them.
    ///        Runs every tick, the interval included.
    void FlushDown(double nowMs, bool everything = false);

    static constexpr double ATD_MAX_MS = 100.0;        ///< Δ上限
    static constexpr double ATD_RAMP_MS = 100.0;       ///< ramp所要時間
    static constexpr double ATD_HYSTERESIS_MS = 200.0; ///< 交戦解除の猶予(ms)
    static constexpr float  ENGAGE_RANGE = 100.0f;     ///< 交戦とみなす距離


    // NetSim (debug): degrade the target player's link, each direction on its
    // own. Every value is applied at exactly one point so no delay is charged
    // twice. Down feeds RewindRttMs and DownLatencyMs; up feeds RewindRttMs only.
    float simDownLatencyMs[2] = { 0, 0 };
    float simDownJitterMs[2] = { 0, 0 };
    float simDownLossPct[2] = { 0, 0 };
    float simUpLatencyMs[2] = { 0, 0 };
    float simUpJitterMs[2] = { 0, 0 };
    float simUpLossPct[2] = { 0, 0 };

    /// @brief An input held back by the uplink NetSim until releaseAtMs.
    struct DelayedInput { PlayerInputPacket pkt; double releaseAtMs; };
    std::deque<DelayedInput> inDelayQueue[2];

    uint32_t starveCount[2] = { 0, 0 };
    uint32_t lastRecvTick[2] = { 0, 0 };  ///< newest tick number seen from each slot
    uint32_t starveRun[2] = { 0, 0 };   ///< consecutive starved ticks per slot
    /// @brief Starving this long means the tick numbering has drifted apart,
    ///        not that a few packets were lost. Rebuild from whatever arrives next.
    static constexpr uint32_t STARVE_RESYNC_TICKS = 60;
    /// @brief How far the server may run past the newest input it has received
    ///        before that counts as an overrun. On the first starved tick a
    ///        late packet looks exactly like an overrun; only an overrun keeps
    ///        the gap open. 15 ticks matches the client's 250ms clamp.
    static constexpr uint32_t OVERRUN_TICKS = 15;


    // --- adaptive input buffer: hold on a late input, shrink when calm ---
    uint32_t holdDebt[2] = { 0, 0 };        ///< net ticks pushed back by holds; capped by MAX_HOLD_DEBT
    uint32_t holdRun[2] = { 0, 0 };         ///< consecutive holds waiting for one late input
    uint32_t lateRun[2] = { 0, 0 };         ///< consecutive packets that arrived entirely too late
    uint32_t holdCount[2] = { 0, 0 };       ///< total holds (STAT)
    uint32_t shrinkCount[2] = { 0, 0 };     ///< total shrinks (match summary)
    uint32_t payback[2] = { 0, 0 };         ///< holds to give back at once: their stall was guessed through anyway
    uint32_t paybackCount[2] = { 0, 0 };    ///< total ticks given back that way (match summary)
    bool     stallGuessed[2] = { false, false }; ///< the current stall has already needed a guess
    uint32_t qMinWindow[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu }; ///< smallest queue seen this window
    uint32_t windowTicks[2] = { 0, 0 };
    bool     shrinkPending[2] = { false, false };
    /// @brief Forget what the adaptive buffer learned. Called when the queue
    ///        starts up, since every rebuild passes through there.
    void ResetAdaptiveBuffer(int i);

    // --- guess scoring: compare each guessed tick with its late real input ---
    uint32_t recvAimTick[2] = { 0, 0 };     ///< tick of the newest packet seen
    Angle16  recvYaw[2][2] = {};            ///< its yaw: [0] = recvAimTick, [1] = one tick before
    struct GuessEntry
    {
        uint32_t tick = 0;
        SimInput used{};           ///< what the sim ran: fire removed, yaw extrapolated
        uint8_t  reuseButtons = 0; ///< the previous input's buttons, fire included
        Angle16  holdYaw = 0;      ///< shadow guess: the previous input's yaw, held
        bool     judged = true;    ///< nothing to judge until a guess is written
    };
    static constexpr uint32_t GUESS_LOG = 64;
    GuessEntry guessLog[2][GUESS_LOG];
    struct GuessStats
    {
        uint32_t judged = 0;
        uint32_t moveMiss = 0;        ///< movement or jump differed
        uint32_t fireMissMasked = 0;  ///< the player was firing but the guess held fire
        uint32_t fireMissReuse = 0;   ///< reusing fire as well would have been wrong
        uint32_t aimMissHold = 0;     ///< held yaw off by more than a degree
        uint32_t aimMissExtrap = 0;   ///< extrapolated yaw off by more than a degree
        uint64_t aimErrHold = 0;      ///< sum of |error| in Angle16 units
        uint64_t aimErrExtrap = 0;
    };
    GuessStats guessStats[2];
    static constexpr int AIM_MISS_UNITS = 182;   ///< one degree in Angle16
    /// @brief Yaw for a guessed tick: the newest packet's rate of turn carried on,
    ///        at most MAX_HOLD_TICKS ahead. Half the error of holding it on EC2.
    Angle16 ExtrapolateYaw(int i, uint32_t tick) const;
    /// @brief Remember a guessed tick so its real input can be scored later.
    void RecordGuess(int i, uint32_t tick, const SimInput& used, uint8_t reuseButtons,
        Angle16 holdYaw);
    /// @brief Score a guess once the real input for that tick turns up late.
    void JudgeGuess(int i, uint32_t tick, const SimInput& real);

    /// @brief One-way down-link delay (ms) before ATD: measured RTT/2 + sim
    ///        down latency. ATD's own input, so it holds neither ATD nor the
    ///        uplink; ATD is driven by the down-link difference by design.
    double DownLatencyMs(int i) const;
    /// @brief Full delay behind what the shooter saw (ms): measured RTT + sim
    ///        down + sim up latency, plus ATD on the faster side. Lag compensation.
    double RewindRttMs(int i) const;

    uint8_t activePattern = 0;
    std::vector<AABB> mapObstacles;   ///< LoS用（AABBはServerPlayer.hのもの）
    void ApplyMapPattern(uint8_t id);
    void BroadcastMapData();
    bool RayBlocked(int a, int b) const;  ///< a→b の視線が障害物で遮られるか

    void ResolveShot(int shooter, const FireEvent& fire);

    /// @brief End the current round. winnerID < 0 means a draw (no score awarded).
    ///        Called both from a kill and from the round timer running out.
    void EndRound(int winnerID);

    // --- deterministic server-side simulation (stage 3) ---
    SimState simState[2];                       ///< authoritative motion state
    SimWorld simWorld;                          ///< fixed-point static world
    /// @brief 受け取った入力と、サーバーに届いた時刻(serverSimTick)。
    ///        ラグ補償で「どれだけ前に撃たれた入力か」を知るために到着時刻を持つ。
    struct QueuedInput
    {
        SimInput in;
        uint32_t arrivalTick;
        uint32_t viewTick;      ///< what the client was showing (1/256 tick, 0 = not declared)
    };
    std::map<uint32_t, QueuedInput> inputQueue[2]; ///< tick -> input (dedup by key)
    SimInput lastInput[2];                      ///< reused when the queue starves
    uint32_t nextTick[2] = { 0, 0 };            ///< next tick to consume
    bool     simStarted[2] = { false, false };  ///< false until the queue buffers up
    uint32_t lastAppliedTick[2] = { 0, 0 };     ///< reported in GameState

    double simAccumMs = 0.0;    ///< 60Hz accumulator (server loop is not 60Hz)
    double lastUpdateMs = 0.0;
    int    intervalTicks = 0;   ///< interval measured in ticks, not seconds

    static constexpr double TICK_MS = 1000.0 / 60.0;
    static constexpr int    INTERVAL_TICKS = 180;  ///< 3 seconds at 60Hz
    static constexpr size_t QUEUE_TARGET = 2;      ///< buffer this many before starting
    /// @brief Longest single wait for one late input. Counted per stall, so a
    ///        latency step followed by jitter still gets its full wait.
    ///        A longer stall is guessed through instead. 6 ticks = 100ms.
    static constexpr uint32_t MAX_HOLD_TICKS = 6;
    /// @brief Most the holds may add in total before inputs are guessed instead.
    ///        Needed as well as the per-stall limit: on EC2 a line that only
    ///        trickled packets through kept every stall short, and the holds
    ///        piled up to 70 ticks (1.2s). Every rebuild resets it, so a latency
    ///        step cannot use it up for good. 12 ticks = 200ms.
    static constexpr uint32_t MAX_HOLD_DEBT = 12;
    /// @brief Packets keep arriving but each one is already entirely behind the
    ///        tick being simulated: the server has run ahead of the stream. A
    ///        stall cannot look like this, since nothing arrives during one.
    static constexpr uint32_t LATE_RESYNC_PACKETS = 3;
    /// @brief If the queue never dropped below two over this many ticks, one
    ///        tick of buffer was never needed and can be given back.
    static constexpr uint32_t SHRINK_WINDOW_TICKS = 60;
    static constexpr int    BURST_MAX = 12;        ///< catch-up credits cap (=200ms). bursts ok, sustained rate = real time
    /// @brief A queue this deep is a stale backlog, not a jitter buffer: the
    ///        holds keep the buffer at what the jitter needs, so anything past
    ///        this arrived in a clump after a stall. Draining it at a tick a
    ///        second left 380ms of extra input delay for 20s on EC2.
    ///        18 ticks = 300ms, above the 12 seen under 80ms of local jitter.
    static constexpr size_t QUEUE_RESYNC = 18;
    uint32_t gameStateSeq[2] = { 0, 0 };   ///< per-player packet sequence (was single)

    uint32_t     serverSimTick = 0;   ///< server-wide sim counter (lag comp key)
    WeaponState  weapon[2];           ///< authoritative weapon state
    int          tickBudget[2] = { BURST_MAX, BURST_MAX }; ///< speed validation: real-time advance credits
    uint16_t     bufferTicks[2] = {}; ///< each client's interp delay in ticks

    uint32_t     viewTick[2] = {};    ///< view tick of the input applied last (1/256 tick, 0 = not declared)
    /// @brief How much older than the server's own measurement (link delay +
    ///        queue wait + at most MAX_INTERP_TICKS of interpolation) a declared
    ///        view tick may be. Only the old side is limited by the estimate:
    ///        that is the side a cheat would use, and the estimate ran high on
    ///        EC2. The new side is bounded by the queue wait alone. 6 ticks = 100ms.
    static constexpr uint32_t VIEW_SLACK_TICKS = 6;
    /// @brief Lag compensation per shooter: how often the declared view tick
    ///        was used, and how far it sat from the old estimate.
    struct ViewStats
    {
        uint32_t shots = 0;      ///< shots resolved
        uint32_t declared = 0;   ///< of those, rewound to a declared view tick
        uint32_t clamped = 0;    ///< declared value pulled back into the trusted range
        double   sumDiff = 0.0;  ///< sum of (declared - estimated) rewind, in ticks
        double   sumAbs = 0.0;   ///< sum of |declared - estimated|
    };
    ViewStats viewStats[2];

    uint32_t     queueWait[2] = {};   ///< 直近に消費した入力がキューで待った tick 数

    static constexpr uint16_t MAX_INTERP_TICKS = 20;  ///< 申告できる補間遅れの上限(333ms)
    static constexpr uint32_t MAX_REWIND_TICKS = 60;  ///< 巻き戻しの上限(1秒)。履歴は128tickある

    /// @brief Advance both players by exactly one 60Hz tick.
    void TickSim();
    /// @brief File an input as if it had just arrived: newest tick seen, the
    ///        client's interp delay, and the three redundant ticks. Shared by
    ///        the direct path and the uplink NetSim, so both count the same.
    void ApplyPlayerInput(int senderID, const PlayerInputPacket& pkt);
    /// @brief Hand over every uplink-delayed input whose release time has come.
    void DrainUplink(double nowMs);
    /// @brief Reset sim state and input queues to the round spawn.
    void ResetRound();
};