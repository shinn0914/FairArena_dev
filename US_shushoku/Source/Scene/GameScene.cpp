/**
 * @file GameScene.cpp
 * @brief GameScene の実装。Phase3 専用サーバー構成対応版。
 */
#include "Scene/GameScene.h"
#include "Render/Graphics.h"
#include "App/Input.h"
#include "Render/DebugRenderer.h"
#include "Render/Sky.h"
#include "Scene/SceneType.h"
#include "Collision/Collision.h"
#include"App/Debug.h"
#include "imgui.h"
#include"App/DevTools.h"
#include"Network/SessionStore.h"
#include"Network/RelayRoute.h"
#include"Sim/Hitbox.h"
#include"Net/TickClock.h"
#include"UI/UiText.h"
#include"App/GameSettings.h"
#include"App/PerfLog.h"
#include<cmath>
#include<cctype>

using namespace DirectX::SimpleMath;

namespace
{
    /// @brief HUD の色。SpriteBatch は乗算済みアルファで混ぜるので、r、g、b にも a を掛けておく
    ///        （Draw の中の RGBA と同じ。キルログ・上部の得点を Draw の外の関数で描くため、step4c）
    DirectX::XMVECTORF32 HudColor(float r, float g, float b, float a)
    {
        DirectX::XMVECTORF32 c = { { { r * a, g * a, b * a, a } } };
        return c;
    }
}

GameScene::GameScene(Graphics& graphics, NetworkManager& net, AudioManager& audioRef,
    const std::string& ip, bool resume, GameMode resumeMode)
    : network(net), audio(audioRef), serverIp(ip)
{
    PerfLog::Scope perf("GameScene を作る（合計）");   // 試合が始まるまでの読み込みの時間
    world.Initialize(graphics);
    const double perfGun = PerfLog::NowMs();
    viewModel.Load(graphics, "assets/Gun_model/OBJ/AssaultRifle_1.obj");
    PerfLog::Took("GameScene 手元の銃", PerfLog::NowMs() - perfGun);
    Billboard::Initialize(graphics);
    Sky::Initialize(graphics);


    WeaponInit(weaponSim, 0);   // 武器0で初期化
    SetNetworkCallbacks();
    options.EnableLeave(true);     // 試合中のメニューには「試合から抜ける」を出す（版7）
    Input::SetWantCapture(true);   // 試合中はカーソルを画面内に固定して隠す
    if (resume)
    {
        // 起動直後に、進行中の試合が残っていた。先に戻るか抜けるかを聞く（版7）。
        // 試合は既に始まっているので、開始待ちのタイムアウトは掛けない
        askResume = true;
        mode = resumeMode;
        gameStarted = false;
        matchBegun = true;
    }
}

void GameScene::SetGrace(uint32_t graceMs)
{
    // 2対2・4人戦は席が試合の終わりまで空いている（版7）。戻れないと分かるのは、サーバーが「試合は無い」と返したとき
    seatKept = (graceMs == GRACE_UNTIL_END);
    reconnectGiveup = seatKept ? RECONNECT_GIVEUP_KEPT : graceMs / 1000.0f + RECONNECT_MARGIN;
}

void GameScene::BeginLeave(uint8_t reason)
{
    if (leaving || finished) return;
    leaving = true;
    leaveReason = reason;
    leaveElapsed = 0.0f;
    askResume = false;
    network.SetLeaveOnJoin(true);   // 繋がっていなければ、繋いだときの JoinSession で伝える
    // 試合の中にいる（繋がって、席に戻っている）なら、今の接続で伝える。届いてからサーバーが切る
    if (gameStarted && !reconnecting)
    {
        network.SendLeaveMatch(reason);
        leaveSent = true;
        reconnectTimer = LEAVE_TIMEOUT;   // 切れるのを待つ間は繋ぎ直さない
    }
    else
    {
        reconnectTimer = 0.0f;            // すぐ繋ぎに行く（JoinSession で抜けると伝える）
    }
    gameStarted = false;   // もう入力は送らない
    reconnecting = true;   // 繋ぎ直しのループで、伝わるのを待つ
    reconnectElapsed = 0.0f;
}

void GameScene::FinishLeave()
{
    SessionStore::Clear();   // 抜けた試合には、起動し直しても戻らない
    leaving = false;
    reconnecting = false;
    resulttype = ResultType::Left;
    finished = true;
    // ここで network.Disconnect() は呼ばない（ENet のイベント処理の最中のことがある。MatchCancelled と同じ）
}

GameScene::~GameScene()
{
    Input::SetWantCapture(false);   // 結果画面ではカーソルを返す
}

int GameScene::EnemyRounds() const
{
    int best = 0;
    for (int t = 0; t < RuleOf(mode).teams; ++t)
        if (t != MyTeam() && teamRounds[t] > best) best = teamRounds[t];
    return best;
}

SpawnPoint GameScene::SpawnOf(int slot) const
{
    if (haveSpawns && slot >= 0 && slot < MAX_PLAYERS) return spawns[slot];
    // MapData がまだ届いていない。前の決め打ち（1対1：席0 は z=-15 から +z、席1 は z=+15 から -z）
    return (slot == 0) ? SpawnPoint{ 0, -15, 0 } : SpawnPoint{ 0, 15, 32768 };
}

void GameScene::PlaceAtSpawn()
{
    const SpawnPoint sp = SpawnOf(playerID);
    world.SetPlayerSpawn(sp.x, sp.z);
    // 出現地点の向きを向く。Angle16 もカメラも、0 が +Z、右回りに増えると +X
    camera.SetLook(sp.yaw * (DirectX::XM_2PI / 65536.0f), 0.0f);
    simState = SimState{};
    simState.pos.x = Fixed::FromInt(sp.x);
    simState.pos.y = Fixed::FromInt(-1);
    simState.pos.z = Fixed::FromInt(sp.z);
}

void GameScene::SnapRemotesToSpawn()
{
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        RemotePlayer* r = world.GetRemotePlayer(s);
        if (!r) continue;
        const SpawnPoint sp = SpawnOf(s);
        r->SnapTo({ (float)sp.x, -1.0f, (float)sp.z }, 100);
        r->SetYaw(sp.yaw * (DirectX::XM_2PI / 65536.0f));
    }
}

void GameScene::OnSelfDown(uint32_t authTick)
{
    selfDown = true;
    downTick = authTick;
    downTimer = 0.0f;
    if (authTick == 0 || authTick >= simTick || simTick - authTick >= (uint32_t)(HIST - 1)) return;

    // authTick より後は、もう倒れた扱いで処理されている。その間の予測を同じやり方
    // （空の入力で物理だけ、武器は回さない）でやり直す。authTick の時点の予測が
    // ずれていても、この後の照らし合わせが直す
    FxVec3 before = simState.pos;
    simState = histState[authTick & (HIST - 1)];
    weaponSim = histWeapon[authTick & (HIST - 1)];
    for (uint32_t t = authTick + 1; t <= simTick; ++t)
    {
        histInput[t & (HIST - 1)] = SimInput{};
        SimStep(simState, SimInput{}, simWorld);
        histState[t & (HIST - 1)] = simState;
        histWeapon[t & (HIST - 1)] = weaponSim;
        // 倒れた後に撃った弾は、サーバーでは撃たれていない。幽霊ヒットに数えない
        ShotEntry& e = shotLog[t % SHOT_LOG];
        if (e.tick == t && e.state == SHOT_PENDING) e.state = SHOT_DONE;
    }

    // 飛んだぶんは見た目のオフセットへ逃がす（照らし合わせと同じ）
    reconcileError.x += before.x.ToFloat() - simState.pos.x.ToFloat();
    reconcileError.y += before.y.ToFloat() - simState.pos.y.ToFloat();
    reconcileError.z += before.z.ToFloat() - simState.pos.z.ToFloat();
    if (reconcileError.Length() > RECONCILE_SNAP) reconcileError = { 0.0f, 0.0f, 0.0f };
}

void GameScene::ClearDown()
{
    selfDown = false;
    downTick = 0;
    downTimer = 0.0f;
    killedBy = -1;
    spectateSlot = -1;
    prevLeft = prevRight = false;
    world.HideRemote(-1);
}

bool GameScene::CanSpectate(int slot)
{
    RemotePlayer* r = world.GetRemotePlayer(slot);
    if (!r || r->GetHP() <= 0) return false;
    // 4人戦は全員が敵なので、生きている全員を見られる。チーム戦は味方だけ（1対1 は誰もいない）
    return mode == GameMode::FreeForAll || r->IsAlly();
}

void GameScene::PickSpectate(int dir)
{
    // 今の人の次（前）の席から順に探す。1周して今の人に戻ったら、その人のまま
    const int start = (spectateSlot >= 0) ? spectateSlot : (dir > 0 ? MAX_PLAYERS - 1 : 0);
    for (int i = 1; i <= MAX_PLAYERS; ++i)
    {
        const int s = ((start + dir * i) % MAX_PLAYERS + MAX_PLAYERS) % MAX_PLAYERS;
        if (CanSpectate(s)) { spectateSlot = s; return; }
    }
    spectateSlot = -1;
}

RemotePlayer* GameScene::SpectateTarget()
{
    return (selfDown && spectateSlot >= 0) ? world.GetRemotePlayer(spectateSlot) : nullptr;
}

int GameScene::ShownHp()
{
    if (RemotePlayer* t = SpectateTarget()) return t->GetHP();
    return world.GetPlayer()->GetHP();
}

void GameScene::SetNetworkCallbacks()
{
    // ゲーム開始通知: playerID を受け取りスポーン位置を設定する
    network.onGameStart = [this](uint8_t id, GameMode m, uint32_t graceMs)
        {
            playerID = id;
            mode = m;
            matchBegun = true;   // 開始待ちのタイムアウトを止める
            SetGrace(graceMs);   // サーバーの猶予より長く粘る。決着を決めるのはサーバー側
            char b[64];
            sprintf_s(b, "[GameScene] GameStart playerID=%u mode=%u", id, (unsigned)m);
            Debug::Log(b);
            // 自分以外の席に相手を割り当て、全員を出現地点に置く（出現地点は先に届いた MapData から）
            world.AssignRemotePlayers(playerID, mode);
            PlaceAtSpawn();
            SnapRemotesToSpawn();
            ClearDown();
            gameStartTime = static_cast<uint32_t>(GetTickCount64());
        };

    // 毎フレームの GameState: RemotePlayer 位置・HP を更新する
    network.onGameState = [this](const GameStatePacket& p)
        {
            if (!resyncPending) gameStarted = true;
            if (inInterval) return;

            roundRemainTicks = p.roundRemainTicks;

            // 自分の席が届いた人数の中に無ければ使わない（席や人数の食い違い）
            if (playerID >= p.playerCount) return;
            world.GetPlayer()->SetHP(p.players[playerID].hp);
            // 自分が倒れた（2対2・4人戦ではラウンドの途中でも試合が続く）。サーバーは、
            // この authTick より後の自分の入力を倒れた扱いで処理している。復帰の直後は
            // 予測の履歴が無いのでやり直さない
            if (p.players[playerID].hp == 0 && !selfDown)
                OnSelfDown(resyncPending ? 0 : p.authTick);

            // 自分以外の全員（味方も敵も）。倒れている人も位置と HP は受け取る
            // （描かないのは World::Draw。補間の遅れを全員で揃えておくため、毎回全員に渡す）
            for (int s = 0; s < p.playerCount && s < MAX_PLAYERS; ++s)
            {
                RemotePlayer* remote = world.GetRemotePlayer(s);
                if (!remote) continue;
                const PlayerView& rv = p.players[s];

                // 向きも位置と一緒に渡し、位置と同じ時刻に補間する（step4b）
                remote->SetNetworkState({ rv.x, rv.y, rv.z }, rv.hp, p.seq, p.serverTick,
                    rv.yaw, (int16_t)rv.pitch);
                // 相手が発砲したら視覚用の弾を出す（当たり判定はサーバー権威なので見た目のみ）
                uint8_t rFired = rv.fired;
                if (rFired && !inInterval)
                {
                    remote->OnFired();                 // 射撃モーション
                    auto rp = remote->GetPosition();
                    audio.Play3D("gunshot", { rp.x, rp.y + 1.5f, rp.z }, 1.0f);

                    // 観戦している人の弾は、自分が撃ったときと同じく画面の銃から出す。
                    // 銃を跳ねさせ、銃口も光らせる
                    const bool watched = (s == spectateSlot && selfDown);
                    if (watched)
                    {
                        recoilTimer = RECOIL_TIME;
                        muzzleTimer = MUZZLE_TIME;
                        muzzleRoll = (float)(rand() % 628) * 0.01f;
                    }
                    world.GetBullets().emplace_back(
                        watched ? MuzzleWorldPos() : DirectX::SimpleMath::Vector3(rp.x, rp.y + 1.5f, rp.z),
                        TracerDir(rv, remote->GetSpeed()),   // リコイルはサーバーのレイと同じ、ばらつきは見た目だけ
                        BULLET_SPEED,
                        watched);       // 観戦している人の弾は、自分の弾と同じく太く描く
                }
            }
            atdDelta = p.atdDeltaMs;
            atdInteracting = (p.atdInteracting != 0);
            atdFasterID = p.atdFasterID;
            // --- リコンシリエーション：authTick の時点の自分の予測を、サーバーの状態と比べる ---
            // 復帰の直後は authTick が 0 でも受け取る。抜けている間にラウンドが切り替わると、
            // サーバーはこの席の tick 番号を捨てていて（ResetRound）、入力が2つ届くまで始めない。
            // 0 を待つと、こちらは同期を待って入力を送らず、サーバーは入力を待つので、どちらも進まない
            if (p.authTick != 0 || resyncPending)
            {
                SimState auth{};
                auth.pos = { Fixed::FromRaw(p.auth.px), Fixed::FromRaw(p.auth.py), Fixed::FromRaw(p.auth.pz) };
                auth.vel = { Fixed::FromRaw(p.auth.vx), Fixed::FromRaw(p.auth.vy), Fixed::FromRaw(p.auth.vz) };
                auth.onGround = (p.auth.onGround != 0);
                auth.prevJump = (p.auth.prevJump != 0);

                //サーバー権威の武器状態を復元
                WeaponState authW{};
                authW.weaponId = p.auth.wWeaponId;
                authW.ammo = p.auth.wAmmo;
                authW.reserve = p.auth.wReserve;
                authW.nextFireTick = p.auth.wNextFireTick;
                authW.reloadEndTick = p.auth.wReloadEndTick;
                authW.prevReload = (p.auth.wPrevReload != 0);
                authW.recoil = p.auth.wRecoil;

                if (resyncPending)
                {
                    // 復帰直後は未ack入力の履歴が無効。再適用せず権威状態をそのまま採用する
                    simState = auth;
                    weaponSim = authW;
                    // 0 のとき（ラウンドが切り替わった）は合わせる番号が無い。今の番号から続ければ、
                    // サーバーは届いた入力の番号から組み直す（ラウンドの始めと同じ）
                    if (p.authTick != 0) simTick = p.authTick;
                    for (ShotEntry& e : shotLog) e = ShotEntry{};   // 復帰前の射撃は突き合わせようがない
                    histBtn[0] = histBtn[1] = histBtn[2] = 0;       // 抜ける前のボタンを重ねて送らない
                    lastAuthTick = simTick;
                    histState[simTick & (HIST - 1)] = auth;
                    histWeapon[simTick & (HIST - 1)] = authW;
                    reconcileError = { 0.0f, 0.0f, 0.0f };
                    simAccum = 0.0f;
                    gameStarted = true;
                    resyncPending = false;
                    reconnecting = false;
                }
                else if (p.authTick > lastAuthTick && p.authTick <= simTick)
                {
                    // サーバーが処理し終えた tick の射撃を締める。ヒット結果は GameState と
                    // 同じ下りのキューで先に送られるので、ここまでに届いていなければ
                    // サーバーは外れと判定している（再送で遅れて届いた分は onHitResult が戻す）
                    uint32_t from = (p.authTick - lastAuthTick > SHOT_LOG)
                        ? p.authTick - SHOT_LOG : lastAuthTick;
                    for (uint32_t t = from + 1; t <= p.authTick; ++t)
                    {
                        ShotEntry& e = shotLog[t % SHOT_LOG];
                        if (e.tick != t || e.state != SHOT_PENDING) continue;
                        if (e.predicted != 0) { e.state = SHOT_GHOST; hitPred.ghost++; }
                        else { e.state = SHOT_DONE; }
                    }
                    lastAuthTick = p.authTick;
                    bool tooOld = (simTick - p.authTick) >= (uint32_t)(HIST - 1);
                    const SimState& mine = histState[p.authTick & (HIST - 1)];
                    const WeaponState& mineW = histWeapon[p.authTick & (HIST - 1)];

                    bool moveMatch = mine.pos == auth.pos
                        && mine.vel == auth.vel
                        && mine.onGround == auth.onGround
                        && mine.prevJump == auth.prevJump;
                    bool wpnMatch = mineW.weaponId == authW.weaponId
                        && mineW.ammo == authW.ammo
                        && mineW.reserve == authW.reserve
                        && mineW.nextFireTick == authW.nextFireTick
                        && mineW.reloadEndTick == authW.reloadEndTick
                        && mineW.prevReload == authW.prevReload
                        && mineW.recoil == authW.recoil;
                    bool match = !tooOld && moveMatch && wpnMatch;

                    if (!match)
                    {
                        FxVec3 before = simState.pos;   // 補正前の予測位置

                        reconcileCount++;

                        // 原因の内訳。資料で「原因不明」としている補正回数を、
                        // どの項目で食い違ったかまで分解する。
                        // 1回の補正が複数に該当するので、合計は回数を超える
                        if (tooOld)                         reconCause[0]++;
                        if (!(mine.pos == auth.pos))        reconCause[1]++;
                        if (!(mine.vel == auth.vel))        reconCause[2]++;
                        if (mine.onGround != auth.onGround) reconCause[3]++;
                        if (mine.prevJump != auth.prevJump) reconCause[4]++;
                        if (!wpnMatch)                      reconCause[5]++;

                        // 【切り分け用】どのフィールドが食い違ったか、どれだけ飛んだか
                        sprintf_s(reconWhy, "%s%s%s%s%s%s",
                            tooOld ? "old " : "",
                            (mine.pos == auth.pos) ? "" : "pos ",
                            (mine.vel == auth.vel) ? "" : "vel ",
                            (mine.onGround == auth.onGround) ? "" : "grd ",
                            (mine.prevJump == auth.prevJump) ? "" : "jmp ",
                            wpnMatch ? "" : "wpn ");
                        reconLastD = sqrtf(
                            (mine.pos.x.ToFloat() - auth.pos.x.ToFloat()) * (mine.pos.x.ToFloat() - auth.pos.x.ToFloat()) +
                            (mine.pos.y.ToFloat() - auth.pos.y.ToFloat()) * (mine.pos.y.ToFloat() - auth.pos.y.ToFloat()) +
                            (mine.pos.z.ToFloat() - auth.pos.z.ToFloat()) * (mine.pos.z.ToFloat() - auth.pos.z.ToFloat()));
                        reconFlash = 0.4f;

                        // 権威状態へ巻き戻し、未ack入力を再適用（移動＋武器を同じ枠組みで）
                        simState = auth;
                        weaponSim = authW;
                        histState[p.authTick & (HIST - 1)] = auth;
                        histWeapon[p.authTick & (HIST - 1)] = authW;
                        for (uint32_t t = p.authTick + 1; t <= simTick; ++t)
                        {
                            SimStep(simState, histInput[t & (HIST - 1)], simWorld);
                            // 倒れた後の tick は、サーバーと同じく武器を回さない（step4b）
                            if (!selfDown || t <= downTick)
                                WeaponStep(weaponSim, histInput[t & (HIST - 1)], t); // FireEventは破棄（弾は予測時に生成済み）
                            histState[t & (HIST - 1)] = simState;
                            histWeapon[t & (HIST - 1)] = weaponSim;
                        }

                        // 飛んだぶんを見た目のオフセットへ逃がす。シムは権威のまま
                        reconcileError.x += before.x.ToFloat() - simState.pos.x.ToFloat();
                        reconcileError.y += before.y.ToFloat() - simState.pos.y.ToFloat();
                        reconcileError.z += before.z.ToFloat() - simState.pos.z.ToFloat();
                        if (reconcileError.Length() > RECONCILE_SNAP)
                            reconcileError = { 0.0f, 0.0f, 0.0f };   // 壁抜け等は隠さない
                    }
                }
            }
        };

    // 命中結果: 被弾が自分ならHP反映（GameState でも更新されるが即時反映用）
    network.onHitResult = [this](const HitResultPacket& p)
        {
            // 誰かが倒れた。サーバーは当たりを全員へ送っているので、自分と関係ないキルも届く（step4c）
            if (p.remainingHP == 0) AddKill(p.shooterID, p.targetID, p.isHeadshot);

            if (p.targetID == playerID)
            {
                // 自分が被弾：HP更新＋赤ビネット＋方向マーカー＋ゴーストバー
                world.GetPlayer()->SetHP(p.remainingHP);
                if (p.remainingHP == 0) killedBy = p.shooterID;   // 倒れた後に「P3 に倒された」と出す
                damageTimer = 0.6f;
                hpGhostDelay = 0.35f;
                if (auto* r = world.GetRemotePlayer(p.shooterID))
                {
                    // 撃った人の位置。被弾の方向マーカーがそちらを指す
                    auto rp = r->GetPosition();
                    damageFrom = { rp.x, rp.y, rp.z };
                }
                audio.Play("hurt", 0.8f);
            }
            else if (p.shooterID == playerID)
            {
                // 自分が命中させた。撃った瞬間に予測でマーカーを出しているので、
                // ここでは予測と突き合わせ、予測していなかった当たりだけマーカーを出す
                ShotEntry& e = shotLog[p.fireTick % SHOT_LOG];
                bool known = (p.fireTick != 0 && e.tick == p.fireTick);
                if (known)
                {
                    hitPred.confirmTicks += simTick - p.fireTick;
                    hitPred.confirmCount++;
                    // 信頼パケットが再送で遅れ、先に GameState を見て外れ扱いにしていた分を戻す
                    if (e.state == SHOT_GHOST) hitPred.ghost--;
                }

                if (known && e.predicted != 0)
                {
                    hitPred.matched++;
                    bool predictedHead = (e.predicted == 2);
                    if (predictedHead != p.isHeadshot)
                    {
                        hitPred.headMismatch++;
                        if (hitMarkTimer > 0.0f) hitMarkHead = p.isHeadshot;   // 出ている間なら色を直す
                    }
                }
                else
                {
                    if (known && e.why != 4)   // ばらつく射撃は、はじめから予測していない
                    {
                        hitPred.late++;
                        // 診断用：予測が外れた理由ごとに数える。縁（縮めた分）以外なら、
                        // サーバーの [Hit] 行と tick で突き合わせられるように位置を残す
                        if (e.why == 1) hitPred.lateMargin++;
                        else if (e.why == 2) hitPred.lateCover++;
                        else hitPred.lateOutside++;
                        if (e.why != 1)
                        {
                            char b[200];
                            snprintf(b, sizeof(b),
                                "[Late] tick=%u why=%u view=%.2f pos=(%.3f,%.3f,%.3f) eye=(%.3f,%.3f,%.3f)",
                                p.fireTick, (unsigned)e.why, e.view / 256.0,
                                e.tx, e.ty, e.tz, e.ex, e.ey, e.ez);
                            Debug::Log(b);
                        }
                    }
                    hitMarkTimer = 0.25f;
                    hitMarkHead = p.isHeadshot;
                    audio.Play("hit", 0.6f);
                }
                if (known) e.state = SHOT_CONFIRMED;

                // キルは予測しない。サーバーの確定でだけ出す
                if (p.remainingHP == 0)
                {
                    killTimer = 0.8f;
                    audio.Play("kill", 0.8f);
                }
            }
        };

    // 勝敗確定: 勝ったチームと自分のチームを比較して結果を決定する
    network.onGameEnd = [this](uint8_t winnerTeam)
        {
            if (winnerTeam == MATCH_DRAW)
            {
                // 引き分け専用のSEが無いのでここでは鳴らさない。
                // win/lose のどちらを鳴らしても誤った結果を伝えてしまう
                resulttype = ResultType::Draw;
            }
            else if (winnerTeam == MATCH_VOID)
            {
                // 誰かのありえない入力で、試合ごと終わった（B2d-1）。勝ち負けが無いので音も鳴らさない
                resulttype = ResultType::Void;
            }
            else
            {
                bool won = (winnerTeam == MyTeam());
                audio.Play(won ? "win" : "lose", 0.8f);
                resulttype = won ? ResultType::Clear : ResultType::Gameover;
            }
            // 命中予測の成績。NetDebug の表示は試合が終わると消えるので、コンソールにも残す
            {
                char b[200];
                double confirmMs = hitPred.confirmCount
                    ? (double)hitPred.confirmTicks / hitPred.confirmCount * (1000.0 / 60.0) : 0.0;
                snprintf(b, sizeof(b),
                    "[HitPred] shots=%u pred=%u ok=%u ghost=%u late=%u(margin %u/cover %u/outside %u) headMis=%u confirm=%.0fms",
                    hitPred.shots, hitPred.predHit, hitPred.matched, hitPred.ghost,
                    hitPred.late, hitPred.lateMargin, hitPred.lateCover, hitPred.lateOutside,
                    hitPred.headMismatch, confirmMs);
                Debug::Log(b);
            }
            SessionStore::Clear();   // 決着したので復帰対象から外す
            finished = true;
        };

    // ラウンド終了: スコアを更新し自スポーン位置をリセット
    network.onRoundEnd = [this](uint8_t winnerTeam, const uint8_t* rounds, uint16_t intervalMs)
        {
            inInterval = true; // インターバル凍結開始
            for (int t = 0; t < MAX_TEAMS; ++t) teamRounds[t] = rounds[t];
            PlaceAtSpawn();
            simState.onGround = true;   // スポーンは床の上。サーバーが返す状態と揃える
            WeaponInit(weaponSim, weaponSim.weaponId);
            ClearDown();   // 倒れていた人も、次のラウンドは生き返る。観戦もやめる

            // 予測履歴を「リセット直後の状態・入力なし」で埋める。
            // tick 番号はラウンドを跨いでも進み続けるが状態はリセットされるため、
            // 前ラウンドの履歴を残すとラウンド境界の tick で必ず不一致になり、
            // 前ラウンドの入力（射撃を含む）が再適用されて弾数が狂う。
            // サーバーも ResetRound で simStarted を false に戻し、冗長送信の
            // 最も古い tick (= simTick-2) から作り直すため、境界の tick は
            // 必ず照合対象になる。
            for (int i = 0; i < HIST; ++i)
            {
                histInput[i] = SimInput{};
                histState[i] = simState;
                histWeapon[i] = weaponSim;
            }
            reconcileError = { 0.0f, 0.0f, 0.0f };   // 見た目のオフセットも持ち越さない

            // 決着の直前に撃った弾の予測は、インターバルに入ると確かめようがない
            // （サーバーは入力を捨て、クライアントは GameState を見ない）。
            // 幽霊ヒットに数えないよう、未確定のまま締める
            for (ShotEntry& e : shotLog)
                if (e.state == SHOT_PENDING) e.state = SHOT_DONE;

            // 相手の出現位置を即時反映（倒れていた人も HP 100 で立ち上がる）
            SnapRemotesToSpawn();
            world.GetBullets().clear();   // インターバル中は Update が止まるので空中で固まる
            hpGhost = 100.0f; hpGhostDelay = 0.0f;
            damageTimer = 0.0f;   // 赤ビネットはラウンドを跨いで残さない
            // killTimer / hitMarkTimer はキル演出そのものなので消さない。
            // インターバル(3秒)より短いので自然に消える。
            world.GetPlayer()->SetHP(100);   // インターバル突入時に自分のHPも満タンへ

            // インターバルの残りはローカルで減算する。
            // インターバル中は GameState が飛んでこないため
            intervalRemain = intervalMs / 1000.0f;
            roundWasDraw = (winnerTeam == ROUND_DRAW);
            // 次の GameState が来るまで前ラウンドの残り時間を出さない
            roundRemainTicks = 0;
        };

    // ラウンド開始: 入力凍結を解除する
    network.onRoundStart = [this]()
        {
            inInterval = false;
            audio.Play("round_start", 0.7f);
            // 冗長送信の履歴を捨てる。残すとインターバル前の射撃入力が
            // 最も古い tick として再生され、開始と同時に1発撃たれてしまう。
            // 向きは現在値を保つ（0 にすると視点が一瞬飛ぶ）
            histBtn[0] = histBtn[1] = histBtn[2] = 0;
            intervalRemain = 0.0f;
        };

    // サーバー切断: 試合未終了なら Disconnect 扱いにする
    network.onPeerDisconnected = [this]()
        {
            if (finished) return;
            // LeaveMatch を送った後に切れた（届いてから切る形なので、サーバーは受け取っている）。繋ぎ直さない（版7）
            if (leaving && leaveSent)
            {
                FinishLeave();
                return;
            }

            // すぐリザルトへ行かず、猶予の間サーバーへ繋ぎ直しに行く。
            // 既に再接続中なら計時を巻き戻さない。戻すと諦める条件に
            // 到達できず、繋ぎ直しを永久に繰り返す
            if (!reconnecting)
            {
                reconnecting = true;
                reconnectElapsed = 0.0f;
            }
            reconnectTimer = 0.0f;
            gameStarted = false;   // 復帰して同期し直すまで入力は送らない
        };

    network.onPeerStatus = [this](bool disconnected, uint16_t graceMs)
        {
            peerDropped = disconnected;
            peerGraceMs = graceMs;
        };
    // マップ受信：Graphics が必要なので、ここでは保存だけして Update で構築する
    network.onMapData = [this](const MapDataPacket& p) 
        {
            pendingMap = p;
            hasPendingMap = true;
            for (int i = 0; i < MAX_PLAYERS; ++i) spawns[i] = p.spawns[i];
            haveSpawns = true;
            simWorld.obstacles.clear();
            for (int i = 0; i < p.count; ++i)
            {
                const MapObstacle& o = p.obstacles[i];
                FxAABB b;
                b.min = { Fixed::FromRaw(o.cx - o.hx), Fixed::FromRaw(o.cy - o.hy), Fixed::FromRaw(o.cz - o.hz) };
                b.max = { Fixed::FromRaw(o.cx + o.hx), Fixed::FromRaw(o.cy + o.hy), Fixed::FromRaw(o.cz + o.hz) };
                simWorld.obstacles.push_back(b);
            }
        };
    network.onResumeSession = [this](uint8_t id, GameMode m, const uint8_t* rounds, uint32_t graceMs)
        {
            // 「抜ける」を選んだ後に、戻る形の JoinSession が先に届いていた。戻ったところで抜けると伝える（版7）
            if (leaving)
            {
                network.SendLeaveMatch(leaveReason);
                leaveSent = true;
                return;
            }
            playerID = id;
            mode = m;
            // 起動し直して戻ったときは、まだ誰も割り当てていない。位置は次の GameState で入る
            world.AssignRemotePlayers(playerID, mode);
            for (int t = 0; t < MAX_TEAMS; ++t) teamRounds[t] = rounds[t];
            SetGrace(graceMs);
            resyncPending = true;
            peerDropped = false;
            // いない人の印は、この後にサーバーが今の分をまとめて送ってくる（PlayerConn。A2）
            for (int s = 0; s < MAX_PLAYERS; ++s) away[s] = false;
            matchBegun = true;
            // 抜けている間の RoundEnd・RoundStart は届いていない。合間のまま止まっていると
            // GameState を見ずに同期できないので、ラウンド中として待つ（合間ならサーバーは
            // GameState を送らず、明けたときに RoundStart が届く）。倒れていたかは次の GameState の HP で戻る
            inInterval = false;
            intervalRemain = 0.0f;
            ClearDown();
        };

    // サーバーが「この試合は始まらない（もう無い）」と伝えてきた。直後に切断が来る
    network.onMatchCancelled = [this](uint8_t reason)
        {
            if (finished) return;
            // 「抜ける」をサーバーが受け付けた。抜けている途中なら、試合がもう無い・席が外れていたときも抜け終えたことにする（版7）
            if (reason == CANCEL_LEFT || leaving)
            {
                Debug::Log("[GameScene] left the match");
                FinishLeave();
                return;
            }
            Debug::Log(reason == CANCEL_UNKNOWN_SESSION
                ? "[GameScene] match cancelled: the server has no such session"
                : reason == CANCEL_VERSION
                ? "[GameScene] match cancelled: the server runs another protocol version"
                : "[GameScene] match cancelled: the opponent did not join");
            SessionStore::Clear();   // 始まらない試合に、再起動後に戻ろうとしないように
            reconnecting = false;
            // 始まる前なら取り消し。試合の途中から復帰しようとして「無い」と言われたなら、
            // その試合はもう終わっている。50秒繋ぎ直しを続けず、切断として結果へ進む
            resulttype = matchBegun ? ResultType::Disconnect : ResultType::Cancelled;
            // 結果の画面に出す理由（A2）
            resultReason = (reason == CANCEL_VERSION) ? ResultReason::Version
                : (reason == CANCEL_NO_OPPONENT) ? ResultReason::NoOpponent
                : matchBegun ? ResultReason::MatchOver : ResultReason::NoSession;
            finished = true;
            // ここで network.Disconnect() は呼ばない。ENet のイベント処理の最中なので、
            // ホストを壊すと落ちる。接続はサーバーが切る
        };

    // 不正な操作が見つかったので外された（版6）。直後に切断が来る。席の鍵はもう無効なので繋ぎ直さない
    network.onKicked = [this](uint8_t reason)
        {
            if (finished) return;
            Debug::Log(reason == KICK_INVALID_INPUT
                ? "[GameScene] kicked: the server found an impossible input"
                : "[GameScene] kicked: the server found repeated suspicious input");
            SessionStore::Clear();   // 再起動しても、外された試合に戻ろうとしないように
            reconnecting = false;
            resulttype = ResultType::Kicked;
            finished = true;
            // MatchCancelled と同じく、ここで network.Disconnect() は呼ばない（ENet のイベント処理の最中）
        };

    // ほかの人の接続が切れた・戻った・抜けた・外された（A2）。キルログに1行出し、得点の印を変える
    network.onPlayerConn = [this](uint8_t slot, uint8_t state)
        {
            if (slot >= MAX_PLAYERS || slot == playerID || state > PCONN_KICKED) return;
            away[slot] = (state != PCONN_BACK);
            awayState[slot] = state;
            AddConnLine(slot, state);
        };

    // 席ごとの表示名（B2c）。英数字と _ だけを拾う（フォントに無い字を出さない）。空の席はゲスト
    network.onPlayerNames = [this](const PlayerNamesPacket& p)
        {
            for (int s = 0; s < MAX_PLAYERS; ++s)
            {
                playerNames[s].clear();
                for (size_t i = 0; i < PLAYER_NAME_MAX && p.names[s][i] != '\0'; ++i)
                {
                    const char ch = p.names[s][i];
                    if (std::isalnum((unsigned char)ch) || ch == '_') playerNames[s] += ch;
                }
            }
        };
}

void GameScene::Update(float dt, Graphics& g)
{
    // 起動し直したとき、進行中の試合に戻るか抜けるかを聞いている（版7）。まだ繋がない
    if (askResume)
    {
        const bool enter = Input::KeyDown(VK_RETURN);
        const bool esc = Input::KeyDown(VK_ESCAPE);
        if (enter && !prevEnter)
        {
            // 戻る：今までの繋ぎ直しのループに乗せる
            askResume = false;
            reconnecting = true;
            reconnectTimer = 0.0f;
            reconnectElapsed = 0.0f;
        }
        else if (esc && !prevEsc)
        {
            BeginLeave(LEAVE_NOT_RETURNING);   // 抜ける：繋いで、JoinSession で戻らずに抜けると伝える
        }
        prevEnter = enter;
        prevEsc = esc;
        return;
    }

    // 試合が始まる前（最初の GameStart まで）の保険。普通はサーバーが 15秒で
    // 取り消しを送ってくるので、ここで諦めるのはサーバーが何も伝えられない時
    // （止まっている、届かない）だけ。開始前の繋ぎ直しも、この時間の中でだけ試す
    if (!matchBegun && !finished)
    {
        joinElapsed += dt;
        if (joinElapsed >= JOIN_TIMEOUT)
        {
            Debug::Log("[GameScene] no GameStart in time, giving up");
            SessionStore::Clear();   // 始まらなかった試合に、再起動後に戻ろうとしないように
            network.Disconnect();    // サーバーの予約の枠を握ったままにしない
            reconnecting = false;
            resulttype = ResultType::Cancelled;
            resultReason = ResultReason::NoStart;
            finished = true;
            return;
        }
        // ゲームサーバーへ UDP で3秒つながらなければ、試合だけ 443番の中継にする
        // （7800番台だけ塞がれた回線。ロビーが中継なら、試合も最初から中継になっている。N2b）
        if (!network.IsConnected() && joinElapsed >= RELAY_SWITCH_SEC
            && !RelayRoute::UseRelay(RelayRoute::Target::Game))
        {
            RelayRoute::SwitchToRelay(RelayRoute::Target::Game);
            network.ConnectToGameServer();
        }
    }

    if (reconnecting)
    {
        // 接続完了と ResumeSession を受け取るため、先に ENet を回す。
        // これが無いと接続成功を検知できず、際限なく接続を重ねてしまう
        network.Update();
        // サーバーから取り消しが届いた。繋ぎ直さない
        if (finished) return;

        reconnectElapsed += dt;
        reconnectTimer -= dt;

        // 抜けている途中（版7）。サーバーが受け付けたら上の network.Update の中で終わる。
        // 伝わらないまま時間が来たら、抜けたことにする（サーバーは試合の終わりか猶予切れで気づく）
        if (leaving)
        {
            leaveElapsed += dt;
            if (leaveElapsed >= LEAVE_TIMEOUT) { FinishLeave(); return; }
        }
        else
        {
            // 繋ぎ直している間も、戻らずに抜けられる（Esc の立ち上がり）
            const bool esc = Input::KeyDown(VK_ESCAPE);
            if (esc && !prevEsc) { prevEsc = esc; BeginLeave(LEAVE_NOT_RETURNING); return; }
            prevEsc = esc;
        }

        if (!leaving && reconnectElapsed >= reconnectGiveup)
        {
            // 猶予切れ。サーバーは既に相手の勝ちで畳んでいる
            SessionStore::Clear();   // 戻れなかったので記録を破棄
            reconnecting = false;
            resulttype = ResultType::Disconnect;
            resultReason = ResultReason::GaveUp;
            finished = true;
            return;
        }

        // 既に繋がっているなら重ねて呼ばない。呼ぶたびにサーバー側へピアが積み上がる
        if (!network.IsConnected() && reconnectTimer <= 0.0f)
        {
            reconnectTimer = RECONNECT_INTERVAL;
            // 鍵は NetworkManager が保持したままなので、接続すれば
            // JoinSession が自動で飛び、サーバーが復帰と判断する
            network.ConnectToGameServer();   // MatchFound か session.txt で覚えたゲームサーバーへ
        }
        return;   // 復帰するまでシムは進めない
    }

    // 試合中は復帰記録の時刻を更新し続ける。
    // 再接続中は上の return で通らないので、時刻は「切断した時点」で止まる
    if (gameStarted && !finished)
    {
        sessionTouchTimer -= dt;
        if (sessionTouchTimer <= 0.0f)
        {
            sessionTouchTimer = SESSION_TOUCH_INTERVAL;
            SessionStore::Touch();
        }
    }

    // フレーム時間のスパイクを拾う。描画側の引っかかりと切り分けるため
    if (dt > dtMax) dtMax = dt;
    dtWindow += dt;
    if (dtWindow >= 1.0f) { dtMaxShown = dtMax; dtMax = 0.0f; dtWindow = 0.0f; }
    if (reconFlash > 0.0f) reconFlash -= dt;
    if (intervalRemain > 0.0f) intervalRemain -= dt;

    options.Update(audio);
    // メニューの「試合から抜ける」が2回押された（版7）。今の接続で伝え、切れるのを待つ
    if (options.TakeLeaveRequest())
    {
        BeginLeave(LEAVE_MENU);
        return;
    }
    network.Update();
#if DEV_TOOLS
    // N3 の試験：F9 でゲームサーバーとの UDP の口を作り直す（NAT の外向きのポートが変わったまね）。
    // 止まらずに続けば、引っ越しが効いている
    {
        static bool f9Held = false;
        const bool f9 = Input::KeyDown(VK_F9) && GetForegroundWindow() == Input::GetWindow();
        if (f9 && !f9Held) network.DevRebindSocket();
        f9Held = f9;
    }
#endif
    // 試合の状態が届くはずの間（ラウンド中で、相手の切断で止まっていない）だけ「届かない」を数える
    netHud.Update(dt, network.GetNetStats(), gameStarted && !finished && !inInterval && !peerDropped);

    // マップ受信済みならここで障害物を構築（Graphics が要るため Update で）
    if (hasPendingMap)
    {
        world.SetObstacles(pendingMap, g);
        hasPendingMap = false;
    }

    // 決定論的移動シム（60Hz固定tick）
    simAccum += dt;
    // ウィンドウのドラッグなどでメッセージループが止まると dt が数秒になる。
    // そのまま回すと数百tickを一度に送り、サーバーの追いつき上限を超えて
    // 差が永久に閉じなくなる。サーバー側と同じ 250ms で頭打ちにする
    if (simAccum > 0.25f) simAccum = 0.25f;
    const float TICK = 1.0f / 60.0f;
    while (simAccum >= TICK)
    {
        simAccum -= TICK;
        if (inInterval || peerDropped) continue;

        SimInput in{};
        // オプションを開いている間は操作を受け付けない。
        // ただし tick は進めて入力(buttons=0)は送り続ける。
        // 送信を止めるとサーバー側の予測と入力レート制限が崩れるため。
        // 倒れている間も受け付けない（クリックは観戦の切り替えに使う）
        if (!options.IsOpen() && !peerDropped && !selfDown)
        {
            if (Input::KeyDown('W'))      in.buttons |= BTN_FWD;
            if (Input::KeyDown('S'))      in.buttons |= BTN_BACK;
            if (Input::KeyDown('A'))      in.buttons |= BTN_LEFT;
            if (Input::KeyDown('D'))      in.buttons |= BTN_RIGHT;
            if (Input::KeyDown(VK_SPACE)) in.buttons |= BTN_JUMP;
            if (Input::KeyDown(VK_LBUTTON)) in.buttons |= BTN_SHOOT;
            if (Input::KeyDown('R'))        in.buttons |= BTN_RELOAD;
        }
        // カメラのヨー/ピッチを Angle16 に量子化
        auto f = camera.GetForward();
        double yawRad = atan2((double)f.x, (double)f.z);
        double fy = (double)f.y;
        if (fy > 1.0) fy = 1.0; else if (fy < -1.0) fy = -1.0;
        double pitchRad = asin(fy);
        in.yaw = (Angle16)(int32_t)llround(yawRad * (65536.0 / 6.283185307179586));
        in.pitch = (Angle16)(int32_t)llround(pitchRad * (65536.0 / 6.283185307179586));

        // 倒れている間はサーバーと同じく、空の入力（向きも 0）で物理だけ進め、武器は回さない。
        // 送る入力は向きを残す（ボタンは上で 0 のまま）
        const SimInput simIn = selfDown ? SimInput{} : in;
        // 移動シム
        SimStep(simState, simIn, simWorld);
        // 武器シム（発砲イベントを受け取る）
        FireEvent fire = selfDown ? FireEvent{} : WeaponStep(weaponSim, in, simTick + 1);

        // 撃とうとしたが弾が無い（押しっぱなしで鳴り続けないよう立ち上がりのみ）
        bool shootNow = (in.buttons & BTN_SHOOT) != 0;
        if (shootNow && !prevShoot && weaponSim.ammo == 0 && weaponSim.reloadEndTick == 0)
            audio.Play("empty", 0.6f);
        prevShoot = shootNow;

        // リロードの立ち上がりで1回だけ鳴らす
        if (weaponSim.reloadEndTick != 0 && prevReloadEnd == 0) audio.Play("reload", 0.7f);
        prevReloadEnd = weaponSim.reloadEndTick;

        simTick++;

        // リコンシリエーション履歴
        histInput[simTick & (HIST - 1)] = simIn;
        histState[simTick & (HIST - 1)] = simState;
        histWeapon[simTick & (HIST - 1)] = weaponSim;

        // 冗長送信用の履歴（[0]が最新）: buttons / yaw / pitch / 見ていた tick
        histBtn[2] = histBtn[1]; histBtn[1] = histBtn[0]; histBtn[0] = in.buttons;
        histYaw[2] = histYaw[1]; histYaw[1] = histYaw[0]; histYaw[0] = in.yaw;
        histPitch[2] = histPitch[1]; histPitch[1] = histPitch[0]; histPitch[0] = in.pitch;
        // この入力を作った時に画面に出ていた相手が、サーバーの何 tick 目か。
        // 相手の位置は直前のフレームの world.Update で補間したもので、その時の値を
        // そのまま送る。サーバーはこの tick へ巻き戻して判定するので、
        // 往復遅延やキュー待ちを推定して足し合わせる必要がない。
        // 入力ごとに持つのは、ロスで次のパケットから復元された入力にも正しい値を付けるため
        // 相手が何人いても値は同じ（全員を同じ GameState から補間している）ので、誰か1人のものを使う。
        // 試合の席が決まる前は相手がいない。0 は申告なし
        RemotePlayer* anyRemote = world.AnyRemotePlayer();
        histView[2] = histView[1]; histView[1] = histView[0];
        histView[0] = anyRemote ? (uint32_t)(anyRemote->GetViewTick() * VIEW_TICK_ONE + 0.5) : 0;

        // 補間の遅れ（tick）。サーバーが「申告 − 推定」を比べるのと、
        // 申告が無いときの推定に使う。補間バッファに1フレーム分を足す。
        // 入力を取る時点で画面に出ているのは1つ前のフレームで補間した相手のため
        double viewDelayMs = (anyRemote ? anyRemote->GetBufferMs() : 50.0) + dt * 1000.0;
        uint16_t bufTicks = (uint16_t)(viewDelayMs / (1000.0 / 60.0) + 0.5);
        // 上限で切る（版6）。フレームが止まった直後は dt が大きく、上限を超えて申告してしまう。
        // サーバーも同じ上限で切るが、超えた申告は M4 で「ありえない入力」として数えるので、ここで止める
        if (bufTicks > TickClock::MAX_BUFFER_TICKS) bufTicks = (uint16_t)TickClock::MAX_BUFFER_TICKS;

        if (gameStarted)
            network.SendPlayerInput(simTick, histBtn, histYaw, histPitch, bufTicks, histView);

        // 発砲したら視覚用のローカル弾を生成（当たり判定はサーバー権威）
        if (fire.fired && !inInterval)
        {
            recoilTimer = RECOIL_TIME;   // ビューモデルを後ろ・上へ蹴る
            muzzleTimer = MUZZLE_TIME;
            muzzleRoll = (float)(rand() % 628) * 0.01f;
            audio.Play("gunshot", 0.7f);
            // 走りながら・跳びながらの弾はばらつく。本当の向きはサーバーしか知らないので、曳光弾は見た目だけ
            const int32_t spread = Spread::Angle(simState);
            if (spread > 0) fire.dir = ShotDir(in.yaw, in.pitch, fire.recoil, VisualSpread(spread));
            world.GetBullets().emplace_back(
                MuzzleWorldPos(),
                ToVector(fire.dir),
                BULLET_SPEED,
                true);          // 自分の弾。曳光弾を太く描く

            // 当たりの予測。simTick はこの入力の tick 番号（サーバーが fireTick として返す値）
            PredictHit(simTick, fire, spread > 0);
        }
    }
    // 補正誤差を指数減衰させ、見た目だけ滑らかに追いつかせる。
    // expf を使うのは、フレーム落ちで dt が大きいとき線形式だと符号が反転するため。
    reconcileError *= expf(-dt / RECONCILE_TAU);
    if (reconcileError.Length() < 0.001f) reconcileError = { 0.0f, 0.0f, 0.0f };

    world.GetPlayer()->SetPosition(
        simState.pos.x.ToFloat() + reconcileError.x,
        simState.pos.y.ToFloat() + reconcileError.y,
        simState.pos.z.ToFloat() + reconcileError.z);

    if (!inInterval)              // ← world.Update をガード
        world.Update(dt, camera);

    auto p = world.GetPlayerPosition();
    camera.SetPosition({ p.x, p.y + 1.5f, p.z });
    camera.Update(dt);
    feel.Update(dt, camera, simState, weaponSim, simTick + 1, !selfDown && !inInterval);

    // 倒れた後：しばらくは倒れた場所の視点のまま（見回せる）。そのあと味方
    // （4人戦は生きている全員）の目の位置から観戦する。見ていた人が倒れたら次の人へ
    if (selfDown && !inInterval)
    {
        downTimer += dt;
        const bool left = !options.IsOpen() && Input::KeyDown(VK_LBUTTON);
        const bool right = !options.IsOpen() && Input::KeyDown(VK_RBUTTON);
        if (downTimer >= DEATH_CAM_TIME)
        {
            if (spectateSlot < 0 || !CanSpectate(spectateSlot)) PickSpectate(+1);
            else if (left && !prevLeft) PickSpectate(+1);     // 左クリックで次の人
            else if (right && !prevRight) PickSpectate(-1);   // 右クリックで前の人
        }
        // 押しっぱなしで倒れたときに、観戦が始まった瞬間に切り替わらないよう、ずっと見ておく
        prevLeft = left;
        prevRight = right;

        world.HideRemote(spectateSlot);   // 観戦している人の体は描かない（カメラが体の中に入る）
        if (RemotePlayer* t = SpectateTarget())
        {
            auto tp = t->GetPosition();
            camera.SetPosition({ tp.x, tp.y + 1.5f, tp.z });
            camera.SetLook(t->GetYaw(), t->GetPitch());
        }
    }
    // 聞き手＝カメラ（観戦中は観戦している人）。カメラの位置と向きを毎フレーム反映する
    auto lp = camera.GetPosition();
    auto lf = camera.GetForward();
    audio.SetListener({ lp.x, lp.y, lp.z }, { lf.x, lf.y, lf.z });
    if (!inInterval)
    {
        // 足音は直前と同じ番号を除いた4種から引くので、同じ音が連続しない
        auto stepName = [this]() {
            int i = rand() % 4;
            if (i >= lastStepIndex) ++i;   // 直前の番号を飛ばす
            lastStepIndex = i;
            char n[16]; sprintf_s(n, "footstep_%02d", i + 1);
            return std::string(n);
            };

        // 自分：2Dで小さめ（自分の足音は方向を持たない）
        float ownSpd = sqrtf(simState.vel.x.ToFloat() * simState.vel.x.ToFloat()
            + simState.vel.z.ToFloat() * simState.vel.z.ToFloat());
        if (simState.onGround && ownSpd > 2.0f)
        {
            footTimerOwn -= dt;
            if (footTimerOwn <= 0.0f) { footTimerOwn = 0.34f; audio.Play(stepName(), 0.35f); }
        }
        else footTimerOwn = 0.0f;

        // 相手：3D定位（対戦の索敵情報になる）。味方の足音も鳴らす
        for (int s = 0; s < MAX_PLAYERS; ++s)
        {
            RemotePlayer* r = world.GetRemotePlayer(s);
            if (!r) continue;
            if (r->GetHP() > 0 && r->GetSpeed() > 2.0f)
            {
                footTimerRemote[s] -= dt;
                if (footTimerRemote[s] <= 0.0f)
                {
                    footTimerRemote[s] = 0.34f;
                    auto rp = r->GetPosition();
                    audio.Play3D(stepName(), { rp.x, rp.y, rp.z }, 0.9f);
                }
            }
            else footTimerRemote[s] = 0.0f;
        }
        // 弾がステージに当たった位置で着弾音。自分・相手どちらの弾でも鳴る
        for (const auto& ip : world.GetImpacts())
            audio.Play3D("impact", { ip.x, ip.y, ip.z }, 0.5f);
    }

    // --- 命中フィードバックのタイマー減衰 ---
    if (hitMarkTimer > 0.0f) hitMarkTimer -= dt;
    if (killTimer > 0.0f) killTimer -= dt;
    // キルログ：出しておく時間を過ぎた行を消す。古い行ほど後ろにあるので、後ろから数を減らす
    for (int i = 0; i < killFeedCount; ++i) killFeed[i].age += dt;
    while (killFeedCount > 0 && killFeed[killFeedCount - 1].age >= KILL_FEED_TIME) --killFeedCount;
    if (damageTimer > 0.0f) damageTimer -= dt;
    if (recoilTimer > 0.0f) recoilTimer -= dt;
    if (muzzleTimer > 0.0f) muzzleTimer -= dt;

    // HPゴーストバー：少し待ってから毎秒60HP分で追いつく
    float hpNow = (float)ShownHp();   // 観戦中は観戦している人の HP
    if (hpGhost > hpNow)
    {
        if (hpGhostDelay > 0.0f) hpGhostDelay -= dt;
        else                     hpGhost -= 60.0f * dt;
        if (hpGhost < hpNow) hpGhost = hpNow;
    }
    else hpGhost = hpNow;   // 回復・リスポーン時は即追従
}

void GameScene::PredictHit(uint32_t fireTick, const FireEvent& fire, bool scattered)
{
    ShotEntry& e = shotLog[fireTick % SHOT_LOG];
    e.tick = fireTick;
    e.predicted = 0;
    e.why = 0;
    e.state = SHOT_PENDING;
    if (scattered) { e.why = 4; return; }   // 当たりは、サーバーの確定が届いたときに出す（予測の成績にも入れない）
    hitPred.shots++;

    // サーバーの FindShotTarget（判定は Fps/ShotJudge と同じ手順を、今この画面に見えている相手に対して行う。
    // サーバーはラグ補償で「撃った側が見ていた位置」へ巻き戻して判定するので、
    // 同じものを見ていることになる。
    // 原点は予測中の自分の目。向きは決定論シムの fire.dir で、サーバーが使う値と同じ
    // （リコイルも入っている。ばらつく射撃は、上で予測をやめている）
    Fixed eyeY = simState.pos.y;
    eyeY += SimConst::EYE_HEIGHT;
    const float ox = simState.pos.x.ToFloat();
    const float oy = eyeY.ToFloat();
    const float oz = simState.pos.z.ToFloat();
    const float dx = fire.dir.x.ToFloat();
    const float dy = fire.dir.y.ToFloat();
    const float dz = fire.dir.z.ToFloat();

    // 診断用：この入力で申告した tick と目の位置を残す（histView[0] がこの入力の分）
    e.view = histView[0];
    e.ex = ox; e.ey = oy; e.ez = oz;

    // 敵を1人ずつ、縮めない箱（サーバーと同じ大きさ）と遮蔽で調べ、いちばん手前の1人を選ぶ。
    // 味方と倒れている人は、サーバーと同じくすり抜ける。
    // 予測が外れでサーバーが当たりだった時に、縁・遮蔽・箱の外のどれが理由だったかも分ける
    Vector3 tp{ 0.0f, 0.0f, 0.0f };   // 選んだ敵の位置（診断にも残す）
    bool    found = false;
    float   bestDist = 0.0f;
    bool    covered = false;          // 箱には当たったが、遮蔽で消えた敵がいた
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        RemotePlayer* r = world.GetRemotePlayer(s);
        if (!r || r->IsAlly() || r->GetHP() <= 0) continue;
        const Vector3 p = r->GetPosition();

        float d = Hitbox::RayHitDist(ox, oy, oz, dx, dy, dz, Hitbox::SHOT_MAX_DIST, Hitbox::HeadBox(p.x, p.y, p.z));
        if (d < 0.0f)
            d = Hitbox::RayHitDist(ox, oy, oz, dx, dy, dz, Hitbox::SHOT_MAX_DIST, Hitbox::BodyBox(p.x, p.y, p.z));
        if (d < 0.0f) continue;

        // 遮蔽。相手の胴の中心までの間に障害物があれば無効（サーバーと同じ基準）
        const float vx = p.x - ox;
        const float vy = p.y + Hitbox::COVER_AIM_HEIGHT - oy;
        const float vz = p.z - oz;
        const float distToTarget = sqrtf(vx * vx + vy * vy + vz * vz);
        bool blocked = false;
        for (const FxAABB& o : simWorld.obstacles)
        {
            const Hitbox::Box ob = { o.min.x.ToFloat(), o.min.y.ToFloat(), o.min.z.ToFloat(),
                                     o.max.x.ToFloat(), o.max.y.ToFloat(), o.max.z.ToFloat() };
            if (Hitbox::RayHitsBox(ox, oy, oz, dx, dy, dz, distToTarget, ob)) { blocked = true; break; }
        }
        if (blocked)
        {
            if (!found) { covered = true; tp = p; }
            continue;
        }

        if (!found || d < bestDist) { found = true; bestDist = d; tp = p; }
    }
    e.tx = tp.x; e.ty = tp.y; e.tz = tp.z;
    if (!found) { e.why = covered ? 2 : 3; return; }

    // 箱は各面を PREDICT_SHRINK だけ内側に寄せる。縁をかすめる弾はサーバーの確定に任せ、
    // 「当たったと出たのにダメージが入らない」を減らす。頭を先に見るのもサーバーと同じ
    const Hitbox::Box head = Hitbox::HeadBox(tp.x, tp.y, tp.z, PREDICT_SHRINK);
    const Hitbox::Box body = Hitbox::BodyBox(tp.x, tp.y, tp.z, PREDICT_SHRINK);
    const bool hitHead = Hitbox::RayHitsBox(ox, oy, oz, dx, dy, dz, Hitbox::SHOT_MAX_DIST, head);
    const bool hitBody = !hitHead
        && Hitbox::RayHitsBox(ox, oy, oz, dx, dy, dz, Hitbox::SHOT_MAX_DIST, body);
    if (!hitHead && !hitBody) { e.why = 1; return; }

    // 当たり。マーカーと命中音をこの場で出す。ダメージ・HP・キルはサーバーの確定を待つ
    e.predicted = hitHead ? 2 : 1;
    hitPred.predHit++;
    hitMarkTimer = 0.25f;
    hitMarkHead = hitHead;
    audio.Play("hit", 0.6f);
}

DirectX::SimpleMath::Vector3 GameScene::MuzzleWorldPos()
{
    using namespace DirectX::SimpleMath;

    auto cp = camera.GetPosition();
    auto cf = camera.GetForward();

    Vector3 fwd(cf.x, cf.y, cf.z);                fwd.Normalize();
    Vector3 right = Vector3(0, 1, 0).Cross(fwd);  right.Normalize();

    // ビューモデルの銃口。localOffset の平行移動(0.18, -0.15, 0.35)に対応する実測値
    return Vector3(cp.x, cp.y, cp.z)
        + fwd * 0.55f + right * 0.16f + Vector3(0.0f, -0.10f, 0.0f);
}

void GameScene::Draw(Graphics& g)
{
    // 影の深度パス：ライト視点でシーンをもう一度描いて深度だけ焼く
    if (g.BeginShadowPass())
    {
        world.Draw(g, camera);
        g.EndShadowPass();
    }
    Sky::Draw(g, camera);   // 空はいちばん先に描く（深度を使わないので、後から描く物が全部上に乗る）
    world.Draw(g, camera);
    // 相手のマズルフラッシュ。壁の陰にいるときは深度で隠れる
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        RemotePlayer* r = world.GetRemotePlayer(s);
        // 観戦している人の分は、画面の銃の銃口に出す（下のビューモデルのところ）
        if (!r || r->GetMuzzleTimer() <= 0.0f || (selfDown && s == spectateSlot)) continue;
        auto m = r->GetMuzzlePosition();
        Billboard::Draw(g, camera, { m.x, m.y, m.z }, 0.5f,
            { 1.0f, 0.85f, 0.45f, 1.0f }, r->GetMuzzleRoll());
    }
    // 一人称ビューモデル（カメラ固定・常に最前面）。倒れた場所の視点の間は出さない。
    // 観戦中は観戦している人の銃として出す
    const bool showGun = !selfDown || SpectateTarget() != nullptr;
    if (viewModel.IsLoaded() && showGun)
    {
        using namespace DirectX;
        // 反動：撃った瞬間に最大、RECOIL_TIME かけて元へ戻る
        float k = (recoilTimer > 0.0f) ? (recoilTimer / RECOIL_TIME) : 0.0f;
        XMMATRIX localOffset =
            XMMatrixScaling(0.10f, 0.10f, 0.10f) *
            XMMatrixRotationY(-XM_PIDIV2 + 0.1f) *
            XMMatrixRotationX(-k * 0.12f) *                  // 銃口を跳ね上げる
            XMMatrixTranslation(0.18f, -0.15f, 0.35f - k * 0.06f);  // 後ろへ引く
        XMMATRIX camWorld = XMMatrixInverse(nullptr, camera.GetViewMatrix());
        g.ClearDepth();                                      // 銃を常に手前に
        viewModel.Draw(g, camera, localOffset * camWorld, VIEWMODEL_FOV);
        // 自分のマズルフラッシュ。銃に隠されないようもう一度深度を捨てる
        if (muzzleTimer > 0.0f)
        {
            DirectX::SimpleMath::Vector3 m = MuzzleWorldPos();
            g.ClearDepth();
            Billboard::Draw(g, camera, { m.x, m.y, m.z }, 0.22f,
                { 1.0f, 0.90f, 0.55f, 1.0f }, muzzleRoll);
        }
    }
    // ネットコード デバッグ表示（揺れ・補間・ロスは、相手の誰で見ても同じ値）
    if (auto* remote = world.AnyRemotePlayer())
    {
#if DEV_TOOLS
        ImGui::Begin("NetDebug");
        ImGui::Text("RTT        : %u ms", network.GetRTT());
        // 入力を送ってから、その tick の権威状態が返るまでの往復（上り＋キュー待ち＋下り）。
        // 上の RTT は ENet の実測で模擬遅延を含まないので、NetSim の効き具合はこちらで見る
        ImGui::Text("Loop       : %d ticks", (int)(simTick - lastAuthTick));
        ImGui::Text("Jitter     : %.1f ms", remote->GetJitterMs());
        ImGui::Text("Interp buf : %.1f ms", remote->GetBufferMs());
        // ATD は1人ずつ（step6）：自分への遅延、誰かと交戦中か、遅延を合わせている相手
        ImGui::Text("ATD delta  : %u ms", atdDelta);
        ImGui::Text("Interacting: %s", atdInteracting ? "ON" : "OFF");
        if (atdFasterID < MAX_PLAYERS) ImGui::Text("ATD match  : P%u", atdFasterID + 1);
        else                           ImGui::Text("ATD match  : -");
        ImGui::Text("Loss       : %.1f %%", remote->GetLossPct());
        ImGui::Text("Bandwidth  : %.1f KB/s", network.GetBandwidthKBps());
        ImGui::Text("Recv rate  : %.0f pkt/s", network.GetPktPerSec());
        ImGui::Text("FPS        : %.0f", ImGui::GetIO().Framerate);
        ImGui::Text("Reconciles : %d", reconcileCount);
        // 命中予測の成績。ok=予測と確定が一致、ghost=予測は当たりだがサーバーは外れ、
        // late=予測は外れだがサーバーは当たり。Confirm は撃ってから確定が届くまでの平均
        ImGui::Text("Hit pred   : %u/%u shots  ok %u  ghost %u  late %u  head-mis %u",
            hitPred.predHit, hitPred.shots, hitPred.matched, hitPred.ghost,
            hitPred.late, hitPred.headMismatch);
        ImGui::Text("Confirm    : %.0f ms avg", hitPred.confirmCount
            ? (double)hitPred.confirmTicks / hitPred.confirmCount * (1000.0 / 60.0) : 0.0);
        ImGui::Checkbox("Debug AABB", &DebugRenderer::enabled);
        ImGui::Checkbox("Sim Debug", &showSimDebug);
        ImGui::End();

        ImGui::Begin("NetSim (server)");
        bool changed = false;
        changed |= ImGui::Checkbox("Enabled", &simEnabled);
        // 劣化させる人。名前は画面と同じ P1〜P4（席の番号＋1）。サーバーはほかの人の設定を
        // 消さないので、1人ずつ選んで値を入れれば、4人それぞれ違う回線にできる（step6）
        for (int s = 0; s < RuleOf(mode).players; ++s)
        {
            char label[8]; sprintf_s(label, "P%d", s + 1);
            if (s > 0) ImGui::SameLine();
            changed |= ImGui::RadioButton(label, &simTarget, s);
        }
        // 下り（サーバー→クライアント）と上り（クライアント→サーバー）は別の値。
        // 1つの値を両方へ掛けると往復で2倍になるので、方向ごとに持たせる
        ImGui::Separator();
        ImGui::Text("Down (server -> client)");
        changed |= ImGui::SliderFloat("Down latency ms", &simDownLatency, 0.0f, 300.0f);
        changed |= ImGui::SliderFloat("Down jitter ms", &simDownJitter, 0.0f, 100.0f);
        changed |= ImGui::SliderFloat("Down loss %", &simDownLoss, 0.0f, 30.0f);
        ImGui::Separator();
        ImGui::Text("Up (client -> server)");
        changed |= ImGui::SliderFloat("Up latency ms", &simUpLatency, 0.0f, 300.0f);
        changed |= ImGui::SliderFloat("Up jitter ms", &simUpJitter, 0.0f, 100.0f);
        changed |= ImGui::SliderFloat("Up loss %", &simUpLoss, 0.0f, 30.0f);
        ImGui::Separator();
        // 揺れは足さない。先入れ先出しなので平均が単純に半分にはならず、表示が嘘になる
        ImGui::Text("RTT +%.0f ms (up %.0f + down %.0f)",
            simUpLatency + simDownLatency, simUpLatency, simDownLatency);
        if (changed)
            network.SendNetSim((uint8_t)simTarget, simEnabled,
                (uint32_t)simDownLatency, (uint32_t)simDownJitter, (uint32_t)simDownLoss,
                (uint32_t)simUpLatency, (uint32_t)simUpJitter, (uint32_t)simUpLoss);
        ImGui::End();
        ImGui::Begin("Map (dev)");
        // サーバーの MapPatterns.h の MapPatternCount() と合わせること。
        // 0=Open(遮蔽なし・検証用) / 1=Skirmish / 2=Ledge
        constexpr uint8_t MAP_PATTERN_COUNT = 3;
        for (uint8_t i = 0; i < MAP_PATTERN_COUNT; ++i) {
            char label[16]; sprintf_s(label, "Pattern %d", i);
            if (ImGui::Button(label)) network.SendMapSelect(i);
            ImGui::SameLine();
        }
        ImGui::End();
#endif
    }

    DebugRenderer::Render(g, camera);

    // ---- HUD (SpriteBatch/SpriteFont) ----
    {
        // SpriteBatch 既定は乗算済みアルファ。半透明を正しく出すため rgb に a を掛ける
        auto RGBA = [](float r, float g, float b, float a)
            {
                DirectX::XMVECTORF32 c; c.f[0] = r * a; c.f[1] = g * a; c.f[2] = b * a; c.f[3] = a; return c;
            };

        int hp = ShownHp();   // 観戦中は観戦している人の HP
        if (hp < 0) hp = 0; else if (hp > 100) hp = 100;
        float hpRatio = hp / 100.0f;

        g.BeginHUD();

        DrawAllyMarkers(g);   // ほかの表示より下に敷く
        if (showGun) g.HudCrosshair(feel.CrosshairGap(camera, g.GetAspectRatio()));   // 倒れた場所の視点の間は、照準も出さない
        const float cx = 640.0f, cy = 360.0f;

        // ① ヒットマーカー：クロスヘアを囲む4本の斜線
        if (hitMarkTimer > 0.0f)
        {
            float a = hitMarkTimer / 0.25f;                 // フェードアウト
            auto  c = hitMarkHead ? RGBA(1.0f, 0.35f, 0.2f, a)   // ヘッドショット=橙赤
                : RGBA(1.0f, 1.0f, 1.0f, a);   // 通常=白
            const float r0 = 8.0f, len = 10.0f, th = 2.5f;
            for (int i = 0; i < 4; ++i)
            {
                float ang = DirectX::XM_PIDIV4 + i * DirectX::XM_PIDIV2;  // 斜め4方向
                float mx = cx + cosf(ang) * (r0 + len * 0.5f);
                float my = cy + sinf(ang) * (r0 + len * 0.5f);
                g.HudQuad(mx, my, len, th, c, ang);
            }
        }

        // ③ キル確定：大きめの X ＋ テキスト
        if (killTimer > 0.0f)
        {
            float a = killTimer > 0.5f ? 1.0f : killTimer / 0.5f;
            auto  c = RGBA(1.0f, 0.25f, 0.25f, a);
            const float len = 26.0f, th = 3.5f;
            g.HudQuad(cx, cy, len, th, c, DirectX::XM_PIDIV4);
            g.HudQuad(cx, cy, len, th, c, -DirectX::XM_PIDIV4);
            std::string k = UiText::ELIMINATED;
            DirectX::XMFLOAT2 ks = g.HudMeasure(k, 0.9f);
            g.HudText(k, cx - ks.x * 0.5f, cy + 44.0f, c, 0.9f);
        }

        // ② 被弾：赤ビネット ＋ 攻撃方向マーカ
        if (damageTimer > 0.0f)
        {
            float a = damageTimer / 0.6f;
            g.HudVignette(RGBA(0.85f, 0.05f, 0.05f, a * 0.75f));

            // 自分の向き基準で攻撃者の方位角を出す（0=正面, +=右）
            auto  f = camera.GetForward();
            auto  me = world.GetPlayerPosition();
            float fx = f.x, fz = f.z;
            float dx = damageFrom.x - me.x, dz = damageFrom.z - me.z;
            float fl = sqrtf(fx * fx + fz * fz), dl = sqrtf(dx * dx + dz * dz);
            if (fl > 0.001f && dl > 0.001f)
            {
                fx /= fl; fz /= fl; dx /= dl; dz /= dl;
                float ang = atan2f(fx * dz - fz * dx, fx * dx + fz * dz);
                const float R = 110.0f;
                float mx = cx + sinf(ang) * R;
                float my = cy - cosf(ang) * R;
                g.HudQuad(mx, my, 46.0f, 6.0f, RGBA(1.0f, 0.15f, 0.15f, a), ang);
            }
        }


        // HPバー（左下）: 枠 + 下地 + 残量(緑→赤) + 数値
        const float bx = 40, by = 660, bw = 320, bh = 26;
        g.HudRect(bx - 2, by - 2, bw + 4, bh + 4, RGBA(0, 0, 0, 0.6f));
        g.HudRect(bx, by, bw, bh, RGBA(0.15f, 0.15f, 0.15f, 0.85f));
        // ゴースト（削られた分を白く残す）→ 本体の順に重ねる
        g.HudRect(bx, by, bw * (hpGhost / 100.0f), bh, RGBA(1.0f, 1.0f, 1.0f, 0.55f));
        g.HudRect(bx, by, bw * hpRatio, bh, RGBA(1.0f - hpRatio, hpRatio, 0.15f, 1.0f));

        // 弾数（右下・右寄せ）。倒れた後は出さない（観戦している人の弾数はサーバーが送っていない）
        if (!selfDown)
        {
            std::string ammo = std::to_string(weaponSim.ammo) + " / " + std::to_string(weaponSim.reserve);
            DirectX::XMFLOAT2 asz = g.HudMeasure(ammo, 1.0f);
            g.HudText(ammo, 1240 - asz.x, 654, RGBA(1, 1, 1, 1), 1.0f);
        }

        // リロード進捗（弾数の上）
        if (weaponSim.reloadEndTick != 0 && !selfDown)
        {
            uint32_t total = GetWeaponDef(weaponSim.weaponId).reloadTicks;
            uint32_t remain = (weaponSim.reloadEndTick > simTick) ? (weaponSim.reloadEndTick - simTick) : 0;
            float prog = (total > 0) ? 1.0f - (float)remain / (float)total : 1.0f;
            const float rx = 1040, ry = 636, rw = 200, rh = 8;
            g.HudRect(rx, ry, rw, rh, RGBA(0.15f, 0.15f, 0.15f, 0.85f));
            g.HudRect(rx, ry, rw * prog, rh, RGBA(1.0f, 0.8f, 0.1f, 1.0f));
        }

        // ラウンドスコア（上中央）とキルログ（右上）（step4c）、回線の状態（左上、H）
        DrawScore(g);
        DrawKillFeed(g);
        netHud.Draw(g, GameSettings::Get().statMode);

        // ラウンドタイマー（スコアの直下）。インターバル中は次ラウンドまでの秒数。
        // roundRemainTicks==0 は「まだ GameState を受けていない」なので何も描かない。
        // 試合開始直後とラウンド開始直後に 0:00 が赤く出るのを防ぐ
        if (inInterval || roundRemainTicks > 0)
        {
            std::string t;
            DirectX::XMVECTORF32 tc = RGBA(1, 1, 1, 1);
            if (inInterval)
            {
                int s = (int)ceilf(intervalRemain);
                if (s < 0) s = 0;
                if (roundWasDraw)
                {
                    // 引き分けはスコアが動かないので、理由を明示しないと
                    // 「何も起きなかった」ように見える
                    t = UiText::DrawNextRound(s);
                    tc = RGBA(1.0f, 0.8f, 0.2f, 1.0f);
                }
                else
                {
                    t = UiText::NextRound(s);
                    tc = RGBA(0.6f, 0.8f, 1.0f, 1.0f);
                }
            }
            else
            {
                // 切り上げ。開始直後に 1:00 と出し、0 は時間切れの瞬間だけにする
                int s = (roundRemainTicks + 59) / 60;
                char buf[16];
                sprintf_s(buf, "%d:%02d", s / 60, s % 60);
                t = buf;
                if (s <= 10) tc = RGBA(1.0f, 0.3f, 0.2f, 1.0f);   // 残り10秒で赤
            }
            DirectX::XMFLOAT2 tsz = g.HudMeasure(t, 1.0f);
            g.HudText(t, 640 - tsz.x * 0.5f, 66, tc, 1.0f);
        }

        // 倒れた後：倒れた場所の視点の間は倒した人、観戦中は誰を見ているか（step4b）
        if (selfDown && !inInterval)
        {
            if (RemotePlayer* t = SpectateTarget())
            {
                // 名前の色は輪郭の光と同じ（味方は青、4人戦で見ている敵は赤）
                std::string s = std::string(UiText::SPECTATING) + "  " + NameOf(spectateSlot);
                DirectX::XMFLOAT2 ssz2 = g.HudMeasure(s, 0.9f);
                g.HudText(s, 640 - ssz2.x * 0.5f, 590,
                    t->IsAlly() ? RGBA(0.45f, 0.75f, 1.0f, 1.0f) : RGBA(1.0f, 0.45f, 0.4f, 1.0f), 0.9f);
                DirectX::XMFLOAT2 hsz = g.HudMeasure(UiText::SPECTATE_HINT, 0.55f);
                g.HudText(UiText::SPECTATE_HINT, 640 - hsz.x * 0.5f, 646, RGBA(0.8f, 0.8f, 0.8f, 0.9f), 0.55f);
            }
            else
            {
                std::string k = (killedBy >= 0) ? UiText::KilledBy(NameOf(killedBy)) : std::string(UiText::KILLED);
                DirectX::XMFLOAT2 ksz = g.HudMeasure(k, 1.0f);
                g.HudText(k, 640 - ksz.x * 0.5f, cy + 100.0f, RGBA(1.0f, 0.35f, 0.3f, 1.0f), 1.0f);
            }
        }

        options.Draw(g);

        // 【切り分け用】補正と描画スパイクを並べて出す
        if (showSimDebug)
        {
            char b[96];
            sprintf_s(b, "RECON %.3f x%d [%s] old%d pos%d vel%d grd%d jmp%d wpn%d",
                reconLastD, reconcileCount, reconWhy,
                reconCause[0], reconCause[1], reconCause[2],
                reconCause[3], reconCause[4], reconCause[5]);
            g.HudText(b, 20, 560,
                reconFlash > 0.0f ? RGBA(1.0f, 0.25f, 0.15f, 1.0f) : RGBA(0.5f, 0.5f, 0.5f, 1.0f), 0.9f);
            sprintf_s(b, "start=%d intv=%d drop=%d opt=%d tick=%u",
                gameStarted ? 1 : 0, inInterval ? 1 : 0, peerDropped ? 1 : 0,
                options.IsOpen() ? 1 : 0, simTick);
            g.HudText(b, 20, 650, RGBA(0.5f, 0.5f, 0.5f, 1.0f), 0.9f);

            sprintf_s(b, "dtMax %.1f ms", dtMaxShown * 1000.0f);
            g.HudText(b, 20, 590,
                dtMaxShown > 0.012f ? RGBA(1.0f, 0.25f, 0.15f, 1.0f) : RGBA(0.5f, 0.5f, 0.5f, 1.0f), 0.9f);
            float spd = sqrtf(
                simState.vel.x.ToFloat() * simState.vel.x.ToFloat() +
                simState.vel.z.ToFloat() * simState.vel.z.ToFloat());
            sprintf_s(b, "spd %.1f / %d", spd, 10);
            g.HudText(b, 20, 620, RGBA(0.5f, 0.5f, 0.5f, 1.0f), 0.9f);
            DirectX::SimpleMath::Vector3 rp{ 0, 0, 0 };
            if (auto* r = world.AnyRemotePlayer()) rp = r->GetPosition();
            sprintf_s(b, "auth=%u remote=(%.1f,%.1f)", lastAuthTick, rp.x, rp.z);
            g.HudText(b, 20, 680, RGBA(0.5f, 0.5f, 0.5f, 1.0f), 0.9f);
        }

        // 相手が切断中。猶予が切れると自分の勝ちで試合が終わる
        if (peerDropped)
        {
            g.HudFillScreen(RGBA(0.0f, 0.0f, 0.0f, 0.45f));
            const char* msg = UiText::OPPONENT_DISCONNECTED;
            DirectX::XMFLOAT2 sz = g.HudMeasure(msg, 1.2f);
            g.HudText(msg, 640 - sz.x * 0.5f, 300, RGBA(1.0f, 0.5f, 0.3f, 1.0f), 1.2f);

            char b[64];
            sprintf_s(b, "%d", (peerGraceMs + 999) / 1000);
            DirectX::XMFLOAT2 nsz = g.HudMeasure(b, 2.0f);
            g.HudText(b, 640 - nsz.x * 0.5f, 350, RGBA(1, 1, 1, 1), 2.0f);
        }

        // 試合が始まる前。相手が GameServer に入ってくるのを待っている。
        // 以前はここで何も出ず、固まったように見えた
        if (!matchBegun)
        {
            g.HudFillScreen(RGBA(0.0f, 0.0f, 0.0f, 0.55f));
            const char* msg = UiText::WAITING_OPPONENT;
            DirectX::XMFLOAT2 sz = g.HudMeasure(msg, 1.2f);
            g.HudText(msg, 640 - sz.x * 0.5f, 320, RGBA(1.0f, 0.8f, 0.2f, 1.0f), 1.2f);

            char b[32];
            sprintf_s(b, "%d", (int)joinElapsed);
            DirectX::XMFLOAT2 nsz = g.HudMeasure(b, 1.6f);
            g.HudText(b, 640 - nsz.x * 0.5f, 370, RGBA(1, 1, 1, 1), 1.6f);
        }

        // 起動し直したとき：進行中の試合に戻るか抜けるかを聞く（版7）
        if (askResume)
        {
            g.HudFillScreen(RGBA(0.0f, 0.0f, 0.0f, 0.65f));
            const std::string ask = UiText::ResumeAsk(mode);
            DirectX::XMFLOAT2 sz = g.HudMeasure(ask, 1.2f);
            g.HudText(ask, 640 - sz.x * 0.5f, 290, RGBA(1.0f, 0.8f, 0.2f, 1.0f), 1.2f);
            DirectX::XMFLOAT2 ksz = g.HudMeasure(UiText::RESUME_ASK_KEYS, 0.9f);
            g.HudText(UiText::RESUME_ASK_KEYS, 640 - ksz.x * 0.5f, 380, RGBA(1, 1, 1, 1), 0.9f);
        }
        // 試合中の切断から繋ぎ直している（または抜けている途中）。開始前の繋ぎ直しは上の表示にまとめる
        else if (reconnecting && matchBegun)
        {
            g.HudFillScreen(RGBA(0.0f, 0.0f, 0.0f, 0.55f));
            const char* msg = leaving ? UiText::LEAVING : UiText::RECONNECTING;
            DirectX::XMFLOAT2 sz = g.HudMeasure(msg, 1.2f);
            g.HudText(msg, 640 - sz.x * 0.5f, 320, RGBA(1.0f, 0.8f, 0.2f, 1.0f), 1.2f);

            if (!leaving)
            {
                // 2対2・4人戦は席が試合の終わりまで空いているので、残り秒数の代わりにそう出す（版7）
                if (seatKept)
                {
                    DirectX::XMFLOAT2 usz = g.HudMeasure(UiText::RECONNECT_UNTIL_END, 0.9f);
                    g.HudText(UiText::RECONNECT_UNTIL_END, 640 - usz.x * 0.5f, 385, RGBA(1, 1, 1, 1), 0.9f);
                }
                else
                {
                    char b[32];
                    sprintf_s(b, "%d", (int)(reconnectGiveup - reconnectElapsed));
                    DirectX::XMFLOAT2 nsz = g.HudMeasure(b, 1.6f);
                    g.HudText(b, 640 - nsz.x * 0.5f, 370, RGBA(1, 1, 1, 1), 1.6f);
                }
                DirectX::XMFLOAT2 hsz = g.HudMeasure(UiText::RECONNECT_LEAVE_HINT, 0.8f);
                g.HudText(UiText::RECONNECT_LEAVE_HINT, 640 - hsz.x * 0.5f, 470, RGBA(0.7f, 0.72f, 0.78f, 1.0f), 0.8f);
            }
        }

        g.EndHUD();
    }
    // 弾のデバッグ表示
    for (auto& bullet : world.GetBullets())
    {
        DebugRenderer::DrawAABB(
            Collision::SetAABB(bullet.Getposition(), 0.2f, 0.2f, 0.2f));
    }

}

std::string GameScene::NameOf(int slot) const
{
    if (slot == playerID) return UiText::YOU;
    if (slot >= 0 && slot < MAX_PLAYERS && !playerNames[slot].empty()) return playerNames[slot];
    return UiText::GuestName(slot);
}

bool GameScene::IsAliveSlot(int slot)
{
    if (slot == playerID) return !selfDown && world.GetPlayer()->GetHP() > 0;
    RemotePlayer* r = world.GetRemotePlayer(slot);
    return r && r->GetHP() > 0;
}

void GameScene::AddKill(int killer, int victim, bool head)
{
    if (killer < 0 || killer >= MAX_PLAYERS || victim < 0 || victim >= MAX_PLAYERS) return;
    // いちばん古い行を押し出して、先頭（いちばん上）に入れる
    if (killFeedCount < KILL_FEED_MAX) ++killFeedCount;
    for (int i = killFeedCount - 1; i > 0; --i) killFeed[i] = killFeed[i - 1];
    killFeed[0] = { killer, victim, head, 0.0f };
}

void GameScene::AddConnLine(int slot, uint8_t state)
{
    if (slot < 0 || slot >= MAX_PLAYERS) return;
    // キルの行と同じく、いちばん古い行を押し出して先頭に入れる。誰のかは killer に入れる
    if (killFeedCount < KILL_FEED_MAX) ++killFeedCount;
    for (int i = killFeedCount - 1; i > 0; --i) killFeed[i] = killFeed[i - 1];
    killFeed[0] = { slot, -1, false, 0.0f, (int)state };
}

void GameScene::DrawKillFeed(Graphics& g)
{
    const float w = 280.0f, h = 30.0f, right = 1260.0f, scale = 0.5f;
    for (int i = 0; i < killFeedCount; ++i)
    {
        const KillEntry& k = killFeed[i];
        // 最後の 0.5 秒で薄くして消す
        const float a = (k.age > KILL_FEED_TIME - 0.5f) ? (KILL_FEED_TIME - k.age) / 0.5f : 1.0f;
        const float x = right - w;
        const float y = 16.0f + i * (h + 6.0f);

        // 接続の知らせの行（A2）：灰色の帯に「P2 の接続が切れました」など。文が長ければ帯を左へ伸ばす
        if (k.conn >= 0)
        {
            const std::string text = UiText::ConnLine(NameOf(k.killer), k.conn);
            const float tw = g.HudMeasure(text, scale).x + 24.0f;
            const float cw = (tw > w) ? tw : w;
            g.HudRect(right - cw, y, cw, h, HudColor(0.24f, 0.26f, 0.31f, a));
            g.HudText(text, right - cw + 12.0f, y + 1.0f, HudColor(1.0f, 1.0f, 1.0f, a), scale);
            continue;
        }

        // 行全体を倒した側の色で塗る（自分と味方は青、敵は赤）。自分が絡む行は金の枠で囲む
        const bool allyKill = (TeamOf(mode, (uint8_t)k.killer) == MyTeam());
        if (k.killer == playerID || k.victim == playerID)
            g.HudRect(x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, HudColor(0.94f, 0.75f, 0.25f, a));
        g.HudRect(x, y, w, h, allyKill ? HudColor(0.18f, 0.5f, 0.84f, a) : HudColor(0.84f, 0.27f, 0.23f, a));

        // 倒した人は左、倒された人は右。自分（「あなた」）の名前は金の文字
        const auto white = HudColor(1.0f, 1.0f, 1.0f, a);
        const auto gold = HudColor(1.0f, 0.88f, 0.54f, a);
        const std::string killer = NameOf(k.killer);
        const std::string victim = NameOf(k.victim);
        g.HudText(killer, x + 12.0f, y + 1.0f, k.killer == playerID ? gold : white, scale);
        g.HudText(victim, x + w - 12.0f - g.HudMeasure(victim, scale).x, y + 1.0f,
            k.victim == playerID ? gold : white, scale);

        // 真ん中に銃の形（機関部と銃身・銃口・握り）。ヘッドショットはその右に印
        const float gx = x + w * 0.5f - 24.0f, gy = y + 11.0f;
        g.HudRect(gx, gy, 30.0f, 6.0f, white);
        g.HudRect(gx + 30.0f, gy + 1.0f, 10.0f, 3.0f, white);
        g.HudRect(gx + 5.0f, gy + 6.0f, 6.0f, 7.0f, white);
        if (k.head) g.HudText(UiText::HEADSHOT, gx + 46.0f, y + 1.0f, HudColor(1.0f, 0.84f, 0.66f, a), scale);
    }
}

void GameScene::DrawScore(Graphics& g)
{
    const int players = RuleOf(mode).players;

    if (mode == GameMode::FreeForAll)
    {
        // 4人戦：4人の得点を並べる。自分は金、倒れた人は暗く。箱は表示名（16文字まで）が入る幅（B2c）
        const float w = 120.0f, h = 44.0f, gap = 8.0f;
        const float x0 = 640.0f - (players * w + (players - 1) * gap) * 0.5f;
        for (int s = 0; s < players; ++s)
        {
            const float x = x0 + s * (w + gap);
            const bool me = (s == playerID);
            const bool alive = IsAliveSlot(s);
            g.HudRect(x, 8.0f, w, h, me ? HudColor(0.88f, 0.69f, 0.19f, alive ? 0.9f : 0.35f)
                : HudColor(0.0f, 0.0f, 0.0f, alive ? 0.45f : 0.2f));
            const auto tc = me ? HudColor(0.16f, 0.12f, 0.0f, 1.0f)
                : alive ? HudColor(1.0f, 1.0f, 1.0f, 1.0f) : HudColor(0.4f, 0.42f, 0.48f, 1.0f);
            const std::string name = NameOf(s);
            const std::string num = std::to_string(teamRounds[TeamOf(mode, (uint8_t)s)]);
            // 長い名前は、箱に収まるまで小さくする
            float ns = 0.42f;
            const float nw = g.HudMeasure(name, ns).x;
            if (nw > w - 6.0f) ns *= (w - 6.0f) / nw;
            g.HudText(name, x + (w - g.HudMeasure(name, ns).x) * 0.5f, 8.0f, tc, ns);
            g.HudText(num, x + (w - g.HudMeasure(num, 0.62f).x) * 0.5f, 20.0f, tc, 0.62f);
            // いない人は、箱の下に「切断中」「抜けた」「外された」を出す（A2）
            if (away[s])
            {
                const char* tag = UiText::AwayTag(awayState[s]);
                g.HudText(tag, x + (w - g.HudMeasure(tag, 0.34f).x) * 0.5f, 8.0f + h + 2.0f,
                    HudColor(0.75f, 0.77f, 0.82f, 1.0f), 0.34f);
            }
        }
        return;
    }

    // 得点「自分 - 相手」。2対2 は数字を味方の青・敵の赤にし、両側に生存マーカーを出す。1対1 は今のまま
    const bool team = (mode == GameMode::Team);
    const float scale = 1.2f;
    const std::string mine = std::to_string(MyRounds());
    const std::string mid = " - ";
    const std::string theirs = std::to_string(EnemyRounds());
    const float total = g.HudMeasure(mine + mid + theirs, scale).x;
    const float left = 640.0f - total * 0.5f;
    const auto white = HudColor(1.0f, 1.0f, 1.0f, 1.0f);
    if (!team)
    {
        g.HudText(mine + mid + theirs, left, 10.0f, white, scale);
        return;
    }
    // 3つに分けて色を変える。測ると末尾の空白は幅に入らないので、「-」は「自分の数 -」の右端に、
    // 相手の数は全体の右端にそろえる
    g.HudText(mine, left, 10.0f, HudColor(0.35f, 0.66f, 1.0f, 1.0f), scale);
    g.HudText("-", left + g.HudMeasure(mine + " -", scale).x - g.HudMeasure("-", scale).x, 10.0f, white, scale);
    g.HudText(theirs, left + total - g.HudMeasure(theirs, scale).x, 10.0f, HudColor(1.0f, 0.42f, 0.37f, 1.0f), scale);

    // 生存マーカー：味方は得点の左、敵は右に□を並べる。倒れると暗く、自分の□には金の下線
    const float size = 22.0f, gap = 6.0f, y = 36.0f;
    float ax = left - 18.0f - size;   // 味方は得点の側から左へ
    float ex = left + total + 18.0f;  // 敵は得点の側から右へ
    for (int s = 0; s < players; ++s)
    {
        const bool ally = (TeamOf(mode, (uint8_t)s) == MyTeam());
        const float a = IsAliveSlot(s) ? 1.0f : 0.25f;
        float x;
        if (ally) { x = ax; ax -= size + gap; }
        else { x = ex; ex += size + gap; }
        // いない人（接続が切れた・抜けた・外された）は、中を塗らずに灰色の枠だけにする（A2）
        if (away[s])
        {
            const auto gray = HudColor(0.6f, 0.62f, 0.68f, 1.0f);
            g.HudRect(x, y, size, 2.0f, gray);
            g.HudRect(x, y + size - 2.0f, size, 2.0f, gray);
            g.HudRect(x, y, 2.0f, size, gray);
            g.HudRect(x + size - 2.0f, y, 2.0f, size, gray);
            continue;
        }
        g.HudRect(x, y, size, size, ally ? HudColor(0.18f, 0.5f, 0.84f, a) : HudColor(0.84f, 0.27f, 0.23f, a));
        if (s == playerID) g.HudRect(x, y + size + 3.0f, size, 3.0f, HudColor(0.94f, 0.75f, 0.25f, 1.0f));
    }
}

void GameScene::DrawAllyMarkers(Graphics& g)
{
    using namespace DirectX;
    const XMMATRIX viewProj = camera.GetViewMatrix() * camera.GetProjectionMatrix(g.GetAspectRatio());
    const XMVECTORF32 color = { { { 0.35f, 0.7f, 1.0f, 1.0f } } };   // 味方の輪郭の光と同じ青
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        RemotePlayer* r = world.GetRemotePlayer(s);
        if (!r || !r->IsAlly() || r->GetHP() <= 0) continue;

        // 頭の少し上を画面の座標へ。カメラの後ろ（w が小さい）は描かない
        const Vector3 p = r->GetPosition();
        const XMVECTOR clip = XMVector4Transform(
            XMVectorSet(p.x, p.y + Hitbox::HEAD_TOP + 0.45f, p.z, 1.0f), viewProj);
        const float w = XMVectorGetW(clip);
        if (w < 0.1f) continue;
        // HUD は 16:9 で真ん中に置かれるので、16:9 でない画面でも合うよう Graphics に変換させる
        const XMFLOAT2 pos = g.NdcToHud(XMVectorGetX(clip) / w, XMVectorGetY(clip) / w);
        const float sx = pos.x;
        const float sy = pos.y;

        // ▼ は、細い横棒を下へ行くほど短くして積んで描く（フォントに ▼ が無いため）
        for (int i = 0; i < 6; ++i)
        {
            const float bw = 14.0f * (6 - i) / 6.0f;
            g.HudRect(sx - bw * 0.5f, sy - 12.0f + i * 2.0f, bw, 2.0f, color);
        }
    }
}

bool GameScene::IsFinished() const
{
    return finished;
}

SceneType GameScene::GetNextScene() const
{
    return SceneType::Result;
}

ResultType GameScene::GetResultType() const
{
    return resulttype;
}

MatchSummary GameScene::GetMatchSummary() const
{
    MatchSummary s;
    s.type = resulttype;
    s.reason = resultReason;
    // スコアは自分から見た向きに直す。teamRounds はサーバーのチーム番号の順
    s.myRounds = (uint8_t)MyRounds();
    s.oppRounds = (uint8_t)EnemyRounds();
    // 4人戦の順位表に使う（step4c）
    s.mode = mode;
    s.mySlot = playerID;
    for (int t = 0; t < MAX_TEAMS; ++t) s.teamRounds[t] = teamRounds[t];
    for (int p = 0; p < MAX_PLAYERS; ++p) s.names[p] = NameOf(p);   // 順位表の呼び方（B2c）
    return s;
}
