/**
 * @file GameScene.h
 * @brief ゲームシーン。Phase3 以降はサーバーから GameState/HitResult/GameEnd を受信して動作する。
 */
#pragma once
#include <cstdint>
#include "Scene/Scene.h"
#include "Scene/SceneType.h"
#include "Scene/ShotFeel.h"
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
#include"UI/NetStatusHud.h"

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
     /// @param resume     起動し直して、進行中の試合が残っていた（戻るか抜けるかを先に聞く。版7）
     /// @param resumeMode その試合のモード（聞く画面に出す）
    GameScene(Graphics& graphics, NetworkManager& net, AudioManager& audio,
        const std::string& serverIp, bool resume = false, GameMode resumeMode = GameMode::Duel);

    ~GameScene();

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override;
    SceneType GetNextScene() const override;

    /// @brief リザルト種別を返す。SceneManager が Result 遷移時に使用する。
    ResultType GetResultType() const;
    /// @brief 結果と、このプレイヤーから見た最終の得点。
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
    NetStatusHud netHud;      ///< 左の回線とフレームの状態（警告と数字。H、H2）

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
    /// @brief 席が試合の終わりまで空いているとき（2対2・4人戦、版7）に、繋ぎ直し続ける上限(s)。
    ///        戻れないと分かるのは、サーバーが「試合は無い」と返したとき
    static constexpr float RECONNECT_GIVEUP_KEPT = 3600.0f;
    bool  seatKept = false;      ///< 席が試合の終わりまで空いている（GameStart・ResumeSession の猶予が 0。版7）

    // 切れた側が戻るか選ぶ（版7）
    bool  askResume = false;     ///< 起動し直したとき、戻るか抜けるかを聞いている（まだ繋がない）
    bool  leaving = false;       ///< 自分で抜けている途中。サーバーに伝えて、切れるのを待つ
    uint8_t leaveReason = 0;     ///< LEAVE_MENU・LEAVE_NOT_RETURNING
    bool  leaveSent = false;     ///< 今の接続で LeaveMatch を送った（この後に切れたら、サーバーは受け取っている）
    float leaveElapsed = 0.0f;   ///< 抜け始めてからの時間(s)
    static constexpr float LEAVE_TIMEOUT = 5.0f;   ///< 伝わらなくても、これだけ待ったら抜けたことにする（サーバーは試合の終わりに気づく）
    bool  prevEnter = true;      ///< Enter・Esc の立ち上がり検出用。作った時点で押していたもの（タイトルの Enter）では反応しない
    bool  prevEsc = true;
    /// @brief 抜け始める。試合の中にいれば今の接続で LeaveMatch を送り、繋がっていなければ次の JoinSession で伝える
    void BeginLeave(uint8_t reason);
    /// @brief 抜け終えた（サーバーが受け付けた・切れた・待ちきった）。記録を消して結果の画面へ
    void FinishLeave();
    /// @brief サーバーが知らせた猶予から、繋ぎ直しを諦めるまでの時間を決める
    void SetGrace(uint32_t graceMs);
    static constexpr float SESSION_TOUCH_INTERVAL = 5.0f; ///< 復帰記録の時刻を更新する間隔(s)
    float sessionTouchTimer = 0.0f;                       ///< 次の更新までの残り(s)

    bool       finished = false;
    bool     peerDropped = false;   ///< 相手が切断中。入力を止めて表示を出す
    uint16_t peerGraceMs = 0;       ///< 猶予の残り(ms)

    bool gameStarted = false; ///< GameState を1回以上受信したら true
    /// @brief GameStart か ResumeSession が届いた、または起動し直した後に試合へ戻った。
    ///        それまでのこの画面は相手が入ってくるのを待っているだけで、
    ///        JOIN_TIMEOUT が効く。
    bool  matchBegun = false;
    float joinElapsed = 0.0f;   ///< GameStart を待っている時間(s)
    /// @brief GameStart をこれだけ待ったら諦める(s)。サーバーの15秒より長い。
    ///        普通はサーバーが先に取りやめて、そう伝えてくる。これは、何も言えない
    ///        サーバー（落ちている、届かない）のときのための備え。
    static constexpr float JOIN_TIMEOUT = 20.0f;
    /// @brief 試合が始まる前に、ゲームサーバーへ UDP でこれだけつながらなければ、試合だけ 443番の中継にする（N2b）
    static constexpr float RELAY_SWITCH_SEC = 3.0f;
    bool inInterval = false; ///< ラウンド間インターバル中は入力・移動を凍結する

    ShotFeel feel;                                ///< 視点の跳ねと照準の開き
    float recoilTimer = 0.0f;                     ///< ビューモデルの反動の残り時間(s)
    static constexpr float RECOIL_TIME = 0.08f;   ///< 反動が戻りきるまで(s)

    float muzzleTimer = 0.0f;                     ///< 自分のマズルフラッシュの残り時間(s)
    float muzzleRoll = 0.0f;                      ///< 面内回転(rad)。撃つたびに変える
    static constexpr float MUZZLE_TIME = 0.045f;  ///< 光っている時間(s)
    static constexpr float BULLET_SPEED = 250.0f;  ///< 見た目の弾速(units/s)。判定はヒットスキャンなので飾り

    ResultType resulttype = ResultType::Clear;
    ResultReason resultReason = ResultReason::None;   ///< 接続が切れた・試合中止のときの理由（結果の画面に出す。A2）
    uint8_t    playerID = 0; ///< サーバーから割り当てられた自分の席
    GameMode   mode = GameMode::Duel;          ///< 試合のモード（GameStart / ResumeSession で受け取る）
    uint8_t    teamRounds[MAX_TEAMS] = {};     ///< チームごとの獲得ラウンド数

    /// @brief 自分のチーム
    uint8_t MyTeam() const { return TeamOf(mode, playerID); }
    /// @brief 自分のチームの獲得ラウンド数
    int MyRounds() const { return teamRounds[MyTeam()]; }
    /// @brief 相手チームの獲得ラウンド数（複数あれば最大。1対1では相手）
    int EnemyRounds() const;
    uint16_t roundRemainTicks = 0;   ///< ラウンドの残り時間（tick。GameState から）
    float    intervalRemain = 0.0f;  ///< 合間の残り時間（秒。自分で数える）
    bool     roundWasDraw = false;   ///< 前のラウンドが引き分けで終わった（時間切れで HP が並んだ）
    uint32_t gameStartTime = 0;  ///< ゲーム開始時刻（ms、タイムスタンプ基準）
    uint32_t atdDelta = 0;           ///< サーバー申告のΔ(ms) ※デバッグ
    bool     atdInteracting = false; ///< 誰かと交戦中 ※デバッグ
    uint8_t  atdFasterID = 255;      ///< 自分への遅延を合わせている相手の席（255 は無し） ※デバッグ
    int   simTarget = 0;      ///< 劣化させる人の席（0〜3）
    bool  simEnabled = false;
    float simDownLatency = 0, simDownJitter = 0, simDownLoss = 0; ///< NetSim のスライダー、サーバー→クライアント
    float simUpLatency = 0, simUpJitter = 0, simUpLoss = 0;       ///< NetSim のスライダー、クライアント→サーバー

    MapDataPacket pendingMap{};   ///< 受信したマップ（Update で構築するため保持）
    bool          hasPendingMap = false;

    /// @brief 席ごとの出現地点。サーバーが MapData で送る（step4。GameStart より先に届く）
    SpawnPoint spawns[MAX_PLAYERS] = {};
    bool       haveSpawns = false;   ///< MapData をまだ受け取っていなければ false
    /// @brief 席の出現地点（受け取っていなければ、1対1 の決め打ちだった z=±15）
    SpawnPoint SpawnOf(int slot) const;
    /// @brief 自分を出現地点へ置き、その向きを向く。シムの状態も出現地点から始める
    void PlaceAtSpawn();
    /// @brief 相手を全員、出現地点へ置き直す（ラウンドの合間）
    void SnapRemotesToSpawn();
    /// @brief 生きている味方の頭の上に ▼ を描く（HUD。壁越しでも見える）
    void DrawAllyMarkers(Graphics& g);

    // --- 倒れた後（step4b）。2対2・4人戦では、ラウンドの途中で倒れても試合が続く ---
    bool     selfDown = false;    ///< このラウンドで自分が倒れている（GameState の自分の HP が 0）
    /// @brief 倒れたと分かった GameState の authTick。サーバーは、これより後の自分の入力を
    ///        倒れた扱い（空の入力で物理だけ、武器は回さない）で処理している
    uint32_t downTick = 0;
    float    downTimer = 0.0f;    ///< 倒れてからの時間(s)
    int      killedBy = -1;       ///< 自分を倒した人の席（分からなければ -1）
    int      spectateSlot = -1;   ///< 観戦している人の席（-1 は観戦していない）
    bool     prevLeft = false;    ///< 前フレームの左クリック。観戦の切り替えを押した瞬間だけにする
    bool     prevRight = false;   ///< 前フレームの右クリック
    static constexpr float DEATH_CAM_TIME = 2.0f;   ///< 倒れた場所の視点のままでいる時間(s)。過ぎたら観戦へ
    /// @brief 自分が倒れたと分かったとき。authTick より後の予測を、サーバーと同じやり方でやり直す。
    ///        authTick が 0 ならやり直さない（復帰の直後。権威の状態をそのまま使う）
    void OnSelfDown(uint32_t authTick);
    /// @brief 倒れた後の状態を消す（試合とラウンドの始め）
    void ClearDown();
    /// @brief 観戦できる人か。チーム戦は生きている味方、4人戦は生きている全員
    bool CanSpectate(int slot);
    /// @brief 観戦する人を選び直す。dir が +1 なら次の席、-1 なら前の席から探す。誰もいなければ -1
    void PickSpectate(int dir);
    /// @brief 観戦している人（いなければ nullptr）
    RemotePlayer* SpectateTarget();
    /// @brief HP バーに出す HP。観戦中は観戦している人の HP
    int ShownHp();

    // --- キルログ（右上）と上部の得点（step4c）---
    struct KillEntry
    {
        int   killer = -1;     ///< 倒した人の席
        int   victim = -1;     ///< 倒された人の席
        bool  head = false;    ///< ヘッドショットか
        float age = 0.0f;      ///< 出してからの時間(s)
        int   conn = -1;       ///< 接続の知らせの行なら PCONN_*（誰のかは killer）。-1 ならキルの行（A2）
    };
    static constexpr int   KILL_FEED_MAX = 5;      ///< 一度に出す行数
    static constexpr float KILL_FEED_TIME = 5.0f;  ///< 1行を出しておく時間(s)
    KillEntry killFeed[KILL_FEED_MAX];   ///< [0] が最新（いちばん上に出す）
    int       killFeedCount = 0;
    /// @brief キルログに1行足す。いちばん古い行は押し出される
    void AddKill(int killer, int victim, bool head);
    /// @brief キルログに、ほかの人の接続の知らせ（「ゲスト2 の接続が切れました」など）を1行足す（A2）
    void AddConnLine(int slot, uint8_t state);
    bool    away[MAX_PLAYERS] = {};        ///< その席の人がいない（接続が切れた・抜けた・外された）。得点の印を変える（A2）
    uint8_t awayState[MAX_PLAYERS] = {};   ///< いない理由（PCONN_*。away が立っているときだけ）
    /// @brief キルログを描く（右上）
    void DrawKillFeed(Graphics& g);
    /// @brief 上部の得点。2対2 は生存マーカー付き、4人戦は4人分の得点を並べる
    void DrawScore(Graphics& g);
    /// @brief 画面に出す呼び方。自分は「あなた」、ほかは表示名（ゲストは「ゲスト2」のように席の番号）
    std::string NameOf(int slot) const;
    std::string playerNames[MAX_PLAYERS];   ///< サーバーが送ってきた席ごとの表示名（B2c）。ゲストは空
    /// @brief その席の人が生きているか（自分は倒れていないか）
    bool IsAliveSlot(int slot);

    SimState simState;     ///< 決定論的移動シムの状態（ローカル予測）
    SimWorld simWorld;     ///< シム用静的ワールド
    float    simAccum = 0; ///< 固定tick累積器
    uint32_t simTick = 0;        ///< クライアントが振る tick 番号
    uint8_t  histBtn[3] = {};    ///< [0] が最新
    uint16_t histYaw[3] = {};
    uint16_t histPitch[3] = {};
    uint32_t histView[3] = {};   ///< 入力ごとの、画面に出ていた相手のサーバー tick（1/256 tick 単位）

    static constexpr int HIST = 128;   ///< 約2秒分の履歴（2のべき乗：tick & 127）
    SimInput histInput[HIST]{};        ///< その tick に使った入力
    SimState histState[HIST]{};        ///< histInput[tick] を使った「後」の状態
    WeaponState histWeapon[HIST]{};    ///< histInput[tick] を使った「後」の武器の状態
    uint32_t lastAuthTick = 0;         ///< 照らし合わせ済みの最新の authTick
    int      reconcileCount = 0;       ///< ImGui 用：補正が起きた回数
    int  reconCause[6] = {};   ///< 補正の原因：old / pos / vel / grd / jmp / wpn

    // --- 命中フィードバック ---
    float hitMarkTimer = 0.0f;   ///< ヒットマーカー残り時間(s)
    bool  hitMarkHead = false;  ///< 直近の命中がヘッドショットか
    float killTimer = 0.0f;   ///< キル確定演出の残り時間(s)
    float damageTimer = 0.0f;   ///< 被弾演出の残り時間(s)
    DirectX::SimpleMath::Vector3 damageFrom = { 0,0,0 }; ///< 被弾時の攻撃者位置
    float hpGhost = 100.0f; ///< HPバーのゴースト値（遅れて追従）
    float hpGhostDelay = 0.0f;   ///< ゴーストが動き出すまでの待ち(s)

    // --- クライアント側の命中予測 ---
    /// @brief 予測するときに、当たりの箱の各面をどれだけ内側へ寄せるか。
    ///        端をかすっただけの射撃はサーバーの確定に任せる。マーカーが遅れる代わりに、
    ///        幻のヒットが減る。
    static constexpr float PREDICT_SHRINK = 0.02f;
    static constexpr uint32_t SHOT_LOG = 128;   ///< 入力の履歴と同じ tick 数
    enum : uint8_t { SHOT_PENDING, SHOT_CONFIRMED, SHOT_GHOST, SHOT_DONE };
    struct ShotEntry
    {
        uint32_t tick = 0;       ///< 撃った入力の tick。0 は未使用
        uint8_t  predicted = 0;  ///< 0 外れ、1 胴、2 頭
        uint8_t  state = SHOT_DONE;
        // --- 診断：サーバーが当たりと確定した射撃を、なぜ外れと予測したか ---
        uint8_t  why = 0;        ///< 1 余白の分だけ、2 遮蔽、3 元の大きさの箱の外、4 ばらつくので予測していない
        uint32_t view = 0;       ///< この入力で送った「画面に出していた tick」（1/256 tick 単位）
        float    tx = 0, ty = 0, tz = 0;   ///< 予測に使った相手の位置
        float    ex = 0, ey = 0, ez = 0;   ///< 予測に使った目の位置
    };
    ShotEntry shotLog[SHOT_LOG];
    struct HitPredStats
    {
        uint32_t shots = 0;         ///< 撃った数
        uint32_t predHit = 0;       ///< 予測でマーカーを出した数
        uint32_t matched = 0;       ///< 予測して、サーバーも当たりと確定した数
        uint32_t ghost = 0;         ///< 予測したのに、サーバーは外れと判定した数
        uint32_t late = 0;          ///< 予測しなかったのに、サーバーが当たりと確定した数
        uint32_t lateMargin = 0;    ///< 遅れ：元の大きさの箱には当たっていて、余白の分だけ外れた
        uint32_t lateCover = 0;     ///< 遅れ：サーバーには無い遮蔽が、クライアントには見えていた
        uint32_t lateOutside = 0;   ///< 遅れ：元の大きさの箱にも当たっていなかった
        uint32_t headMismatch = 0;  ///< 頭か胴かが、サーバーと違った数
        uint32_t confirmTicks = 0;  ///< 撃ってから確定までの tick の合計
        uint32_t confirmCount = 0;
    };
    HitPredStats hitPred;
    /// @brief この画面での射撃を、サーバーと同じやり方で判定し、
    ///        当たっていればすぐにヒットマーカーを出す。
    /// @param scattered ばらつく射撃（走りながら・跳びながら）。どこへ飛ぶかはサーバーしか知らないので、予測しない
    void PredictHit(uint32_t fireTick, const FireEvent& fire, bool scattered);

    float footTimerOwn = 0.0f;    ///< 自分の足音インターバル
    float footTimerRemote[MAX_PLAYERS] = {}; ///< 相手の足音インターバル（席ごと）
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

