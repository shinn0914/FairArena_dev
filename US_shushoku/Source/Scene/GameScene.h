/**
 * @file GameScene.h
 * @brief ゲームシーン。Phase3 以降はサーバーから GameState/HitResult/GameEnd を受信して動作する。
 */
#pragma once
#include <cstdint>
#include "Scene/Scene.h"
#include "Scene/SceneType.h"
#include "World/World.h"
#include "World/Camera.h"
#include "Scene/ResultScene.h"
#include "Network/NetworkManager.h"
#include"Sim/MoveSim.h"
#include"Sim/WeaponSim.h"
#include "App/AudioManager.h"
#include"Render/Model.h"
#include"Render/Billboard.h"
#include"UI/OptionsOverlay.h"

class Graphics;

/**
 * @class GameScene
 * @brief 1試合のゲームを管理するシーン。
 *        入力を PlayerInput/ShootInput としてサーバーに送信し、
 *        GameState/HitResult/GameEnd を受信して描画・結果判定を行う。
 */
class GameScene : public Scene
{
public:
    /**
     * @brief コンストラクタ。ワールドを初期化しコールバックを登録する。
     * @param graphics グラフィクス参照
     * @param net      NetworkManager 参照
     */
    GameScene(Graphics& graphics, NetworkManager& net, AudioManager& audio,
        const std::string& serverIp, bool resume = false);

    ~GameScene();

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override;
    SceneType GetNextScene() const override;

    /// @brief リザルト種別を返す。SceneManager が Result 遷移時に使用する。
    ResultType GetResultType() const;
    /// @brief The result plus the final score from this player's side.
    MatchSummary GetMatchSummary() const;

private:
    /// @brief NetworkManager のコールバックをセットする。
    void SetNetworkCallbacks();

    /// @brief ビューモデルの銃口のワールド位置。
    ///        マズルフラッシュと曳光弾の発射点で共有する（ズレると不自然になる）。
    DirectX::SimpleMath::Vector3 MuzzleWorldPos();

    World          world;
    Camera         camera;
    NetworkManager& network;
    Model viewModel;   ///< 自分視点の銃（一人称ビューモデル）
    OptionsOverlay options;   ///< ESC で開く設定画面

    std::string serverIp;        ///< ロビーの住所（繋ぎ直し先のゲームサーバーは NetworkManager が覚えている）
    bool  reconnecting = false;  ///< 切断後、復帰を試みている
    float reconnectTimer = 0.0f; ///< 次の試行までの残り(s)
    float reconnectElapsed = 0.0f; ///< 切断からの経過(s)
    bool  resyncPending = false; ///< 復帰直後。次の権威状態をそのまま採用する

    static constexpr float RECONNECT_INTERVAL = 3.0f;  ///< 試行間隔(s)
    /// @brief 諦めるまでの既定値(s)。GameStart / ResumeSession を受け取った
    ///        時点で、サーバーの猶予に合わせて上書きされる
    static constexpr float RECONNECT_GIVEUP_DEFAULT = 50.0f;
    /// @brief サーバーの猶予への上乗せ(s)。必ずサーバーより長く保つこと。
    ///        先に諦めると、サーバーがまだ受け入れる状態で復帰を捨ててしまう
    static constexpr float RECONNECT_MARGIN = 5.0f;
    float reconnectGiveup = RECONNECT_GIVEUP_DEFAULT;
    static constexpr float SESSION_TOUCH_INTERVAL = 5.0f; ///< 復帰記録の時刻を更新する間隔(s)
    float sessionTouchTimer = 0.0f;                       ///< 次の更新までの残り(s)

    bool       finished = false;
    bool     peerDropped = false;   ///< 相手が切断中。入力を止めて表示を出す
    uint16_t peerGraceMs = 0;       ///< 猶予の残り(ms)

    bool gameStarted = false; ///< GameState を1回以上受信したら true
    /// @brief GameStart or ResumeSession has arrived, or this scene resumes a
    ///        match after a restart. Until then the scene is only waiting for
    ///        the opponent to join, and JOIN_TIMEOUT applies.
    bool  matchBegun = false;
    float joinElapsed = 0.0f;   ///< time spent waiting for GameStart (s)
    /// @brief Give up waiting for GameStart after this long (s). Longer than the
    ///        server's 15s: normally the server cancels first and says so. This
    ///        only covers a server that cannot say anything (down, unreachable).
    static constexpr float JOIN_TIMEOUT = 20.0f;
    bool inInterval = false; ///< ラウンド間インターバル中は入力・移動を凍結する

    float recoilTimer = 0.0f;                     ///< ビューモデルの反動の残り時間(s)
    static constexpr float RECOIL_TIME = 0.08f;   ///< 反動が戻りきるまで(s)

    float muzzleTimer = 0.0f;                     ///< 自分のマズルフラッシュの残り時間(s)
    float muzzleRoll = 0.0f;                      ///< 面内回転(rad)。撃つたびに変える
    static constexpr float MUZZLE_TIME = 0.045f;  ///< 光っている時間(s)
    static constexpr float BULLET_SPEED = 250.0f;  ///< 見た目の弾速(units/s)。判定はヒットスキャンなので飾り

    ResultType resulttype = ResultType::Clear;
    uint8_t    playerID = 0; ///< サーバーから割り当てられた自分の席
    GameMode   mode = GameMode::Duel;          ///< 試合のモード（GameStart / ResumeSession で受け取る）
    uint8_t    teamRounds[MAX_TEAMS] = {};     ///< チームごとの獲得ラウンド数

    /// @brief 自分のチーム
    uint8_t MyTeam() const { return TeamOf(mode, playerID); }
    /// @brief 描画する相手の席。自分と別のチームの最初の席（1対1では相手）。
    ///        4人を描き分けるのは step4。見つからなければ -1
    int OpponentSlot(int playerCount) const;
    /// @brief 自分のチームの獲得ラウンド数
    int MyRounds() const { return teamRounds[MyTeam()]; }
    /// @brief 相手チームの獲得ラウンド数（複数あれば最大。1対1では相手）
    int EnemyRounds() const;
    uint16_t roundRemainTicks = 0;   ///< remaining round time in ticks (from GameState)
    float    intervalRemain = 0.0f;  ///< remaining interval in seconds (counted locally)
    bool     roundWasDraw = false;   ///< last round ended in a draw (equal HP at time up)
    uint32_t gameStartTime = 0;  ///< ゲーム開始時刻（ms、タイムスタンプ基準）
    uint32_t atdDelta = 0;           ///< サーバー申告のΔ(ms) ※デバッグ
    bool     atdInteracting = false; ///< 交戦中 ※デバッグ
    uint8_t  atdFasterID = 0;        ///< 速い側の席 ※デバッグ
    int   simTarget = 0;      ///< 劣化対象 P0/P1
    bool  simEnabled = false;
    float simDownLatency = 0, simDownJitter = 0, simDownLoss = 0; ///< NetSim sliders, server -> client
    float simUpLatency = 0, simUpJitter = 0, simUpLoss = 0;       ///< NetSim sliders, client -> server

    MapDataPacket pendingMap{};   ///< 受信したマップ（Update で構築するため保持）
    bool          hasPendingMap = false;

    SimState simState;     ///< 決定論的移動シムの状態（ローカル予測）
    SimWorld simWorld;     ///< シム用静的ワールド
    float    simAccum = 0; ///< 固定tick累積器
    uint32_t simTick = 0;        ///< client-issued tick number
    uint8_t  histBtn[3] = {};    ///< [0]=newest
    uint16_t histYaw[3] = {};
    uint16_t histPitch[3] = {};
    uint32_t histView[3] = {};   ///< server tick of the opponent on screen at each input (1/256 tick)

    static constexpr int HIST = 128;   ///< ~2s of history (power of two: tick & 127)
    SimInput histInput[HIST]{};        ///< input applied at that tick
    SimState histState[HIST]{};        ///< state AFTER applying histInput[tick]
    WeaponState histWeapon[HIST]{};    ///< weapon state AFTER applying histInput[tick]
    uint32_t lastAuthTick = 0;         ///< newest authTick already reconciled
    int      reconcileCount = 0;       ///< ImGui: how many corrections happened
    int  reconCause[6] = {};   ///< old / pos / vel / grd / jmp / wpn

    // --- 命中フィードバック ---
    float hitMarkTimer = 0.0f;   ///< ヒットマーカー残り時間(s)
    bool  hitMarkHead = false;  ///< 直近の命中がヘッドショットか
    float killTimer = 0.0f;   ///< キル確定演出の残り時間(s)
    float damageTimer = 0.0f;   ///< 被弾演出の残り時間(s)
    DirectX::SimpleMath::Vector3 damageFrom = { 0,0,0 }; ///< 被弾時の攻撃者位置
    float hpGhost = 100.0f; ///< HPバーのゴースト値（遅れて追従）
    float hpGhostDelay = 0.0f;   ///< ゴーストが動き出すまでの待ち(s)

    // --- client-side hit prediction ---
    /// @brief How far each face of the hit boxes is pulled in when predicting.
    ///        A shot that only grazes the edge is left for the server to
    ///        confirm: a late marker in exchange for fewer ghost hits.
    static constexpr float PREDICT_SHRINK = 0.02f;
    static constexpr uint32_t SHOT_LOG = 128;   ///< as many ticks as the input history
    enum : uint8_t { SHOT_PENDING, SHOT_CONFIRMED, SHOT_GHOST, SHOT_DONE };
    struct ShotEntry
    {
        uint32_t tick = 0;       ///< tick of the input that fired; 0 = unused
        uint8_t  predicted = 0;  ///< 0 miss, 1 body, 2 head
        uint8_t  state = SHOT_DONE;
        // --- diagnosis: why a shot the server confirmed was predicted a miss ---
        uint8_t  why = 0;        ///< 1 only the margin, 2 cover, 3 outside the full-size box
        uint32_t view = 0;       ///< view tick sent with this input (1/256 tick)
        float    tx = 0, ty = 0, tz = 0;   ///< target position the prediction used
        float    ex = 0, ey = 0, ez = 0;   ///< eye position the prediction used
    };
    ShotEntry shotLog[SHOT_LOG];
    struct HitPredStats
    {
        uint32_t shots = 0;         ///< shots fired
        uint32_t predHit = 0;       ///< marker shown on prediction
        uint32_t matched = 0;       ///< predicted, and the server confirmed it
        uint32_t ghost = 0;         ///< predicted, but the server judged a miss
        uint32_t late = 0;          ///< not predicted, confirmed by the server
        uint32_t lateMargin = 0;    ///< late: the full-size box was hit, only the margin missed
        uint32_t lateCover = 0;     ///< late: the client saw cover the server did not
        uint32_t lateOutside = 0;   ///< late: missed even the full-size box
        uint32_t headMismatch = 0;  ///< head/body differed from the server's
        uint32_t confirmTicks = 0;  ///< sum of ticks from a shot to its confirmation
        uint32_t confirmCount = 0;
    };
    HitPredStats hitPred;
    /// @brief Judge the shot on this screen the way the server will, and show
    ///        the hit marker at once if it lands.
    void PredictHit(uint32_t fireTick, const FireEvent& fire);

    float footTimerOwn = 0.0f;    ///< 自分の足音インターバル
    float footTimerRemote = 0.0f; ///< 相手の足音インターバル
    int      lastStepIndex = 0;   ///< 直前に鳴らした足音の番号(0..4)。連続を避けるため
    bool     prevShoot = false;   ///< 前フレームの射撃ボタン。弾切れ音を立ち上がりだけにする
    uint32_t prevReloadEnd = 0;   ///< 前フレームの reloadEndTick。リロード音を1回だけ鳴らす

    // --- 引っかかりの原因切り分け用（特定できたら削除）---
    float reconFlash = 0.0f;    ///< 補正発生からの点灯時間(s)
    float reconLastD = 0.0f;    ///< 直近の補正量(m)
    float dtMax = 0.0f;         ///< 集計中のフレーム時間の最大値(s)
    float dtWindow = 0.0f;      ///< 集計窓(s)
    float dtMaxShown = 0.0f;    ///< 表示用に確定した最大フレーム時間(s)
    char reconWhy[32] = {};   ///< 直近の補正で食い違ったフィールド

    /// @brief 補正で飛んだぶんを見た目だけ吸収するオフセット
    DirectX::SimpleMath::Vector3 reconcileError{ 0.0f, 0.0f, 0.0f };
    static constexpr float RECONCILE_TAU = 0.08f;   ///< 誤差が 1/e になるまで(s)
    static constexpr float RECONCILE_SNAP = 2.0f;   ///< これ以上は隠さず即座に合わせる

    /// @brief ビューモデル専用の垂直FOV。世界のFOVを変えても銃の見え方を固定する
    static constexpr float VIEWMODEL_FOV = 45.0f;

    bool showSimDebug = false;   ///< RECON / dtMax / spd の HUD 表示
    
    WeaponState weaponSim;  ///< 決定論的武器状態（予測）

    AudioManager& audio;   ///< SceneManager が所有。ここでは参照するだけ
};

