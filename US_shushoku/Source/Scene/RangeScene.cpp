/**
 * @file RangeScene.cpp
 * @brief 射撃場の実装。動きと武器の進め方、描き方は GameScene から通信を除いた形。
 */
#include "Scene/RangeScene.h"
#include "Render/Graphics.h"
#include "Render/Billboard.h"
#include "Render/Sky.h"
#include "Render/DebugRenderer.h"
#include "App/Input.h"
#include "App/AudioManager.h"
#include "App/PerfLog.h"
#include "Sim/Hitbox.h"
#include "UI/UiParts.h"
#include "UI/UiText.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace DirectX::SimpleMath;

namespace
{
    constexpr float TICK = 1.0f / 60.0f;
    constexpr float RECOIL_TIME = 0.08f;     ///< 銃の跳ね上げが戻りきるまで(s)
    constexpr float MUZZLE_TIME = 0.045f;    ///< 銃口が光っている時間(s)
    constexpr float BULLET_SPEED = 250.0f;   ///< 見た目の弾の速さ。判定はすぐに決めるので飾り
    constexpr float VIEWMODEL_FOV = 45.0f;   ///< 手前の銃だけの視野角
    constexpr float RESPAWN_TIME = 1.5f;     ///< 倒した的が戻るまで(s)
    constexpr float TARGET_YAW = DirectX::XM_PI;   ///< 的の向き。-Z（撃つ人の側）を向く

    // 自分の出る所。+Z を向く
    constexpr int SPAWN_X = 0;
    constexpr int SPAWN_Z = -15;

    /// @brief 小数を Q16.16 の生の値にする（マップの箱は生の値で持つ）
    constexpr int32_t Q(float v) { return (int32_t)(v * 65536.0f); }

    // 射撃場の箱。高さは試合のマップと同じ決まり（GameServer/MapPatterns.h の表）
    //                               cx        cy          cz        hx       hy         hz
    const MapObstacle OBSTACLES[] =
    {
        { Q(-6.0f), Q(0.5f),    Q(-9.0f), Q(1.2f), Q(1.5f),   Q(1.2f) },   // 遮蔽。陰から出て撃つ練習
        { Q(6.0f),  Q(-0.625f), Q(-9.0f), Q(1.5f), Q(0.375f), Q(1.5f) },   // 段。乗って撃つ練習
    };

    /// @brief 的の置き方
    struct TargetDef { float x, z, swing, speed; };
    const TargetDef TARGETS[RangeScene::TARGET_COUNT] =
    {
        { -5.0f, -5.0f, 0.0f, 0.0f },   // 近い（出る所から約 11）
        {  0.0f,  3.0f, 4.0f, 3.0f },   // 中くらい（約 18）。左右に動く
        {  5.0f, 12.0f, 0.0f, 0.0f },   // 遠い（約 27）
    };

    // 左上の記録の枠（HUD の 1280x720 座標）
    constexpr float PANEL_X = 20.0f;
    constexpr float PANEL_Y = 16.0f;
    constexpr float PANEL_W = 400.0f;
    constexpr float PANEL_H = 236.0f;
}

RangeScene::RangeScene(Graphics& g, AudioManager& audioRef)
    : audio(audioRef)
{
    PerfLog::Scope perf("RangeScene を作る（合計）");
    world.Initialize(g);                                  // 的に使う、相手の模型を3体作る
    world.AssignRemotePlayers(0, GameMode::FreeForAll);   // 自分は席0。席1〜3が的（全員が敵の色になる）
    viewModel.Load(g, "assets/Gun_model/OBJ/AssaultRifle_1.obj");
    Billboard::Initialize(g);
    Sky::Initialize(g);

    // 射撃場の箱を、描く世界とシムの世界の両方に置く（試合で MapData を受け取ったときと同じ形）
    MapDataPacket map{};
    map.count = (uint8_t)(sizeof(OBSTACLES) / sizeof(OBSTACLES[0]));
    for (int i = 0; i < map.count; ++i)
    {
        const MapObstacle& o = OBSTACLES[i];
        map.obstacles[i] = o;
        FxAABB b;
        b.min = { Fixed::FromRaw(o.cx - o.hx), Fixed::FromRaw(o.cy - o.hy), Fixed::FromRaw(o.cz - o.hz) };
        b.max = { Fixed::FromRaw(o.cx + o.hx), Fixed::FromRaw(o.cy + o.hy), Fixed::FromRaw(o.cz + o.hz) };
        simWorld.obstacles.push_back(b);
    }
    world.SetObstacles(map, g);

    // 自分を出る所に置く。床は y = -1
    world.SetPlayerSpawn((float)SPAWN_X, (float)SPAWN_Z);
    camera.SetLook(0.0f, 0.0f);
    simState.pos.x = Fixed::FromInt(SPAWN_X);
    simState.pos.y = Fixed::FromInt(-1);
    simState.pos.z = Fixed::FromInt(SPAWN_Z);
    WeaponInit(weapon, 0);

    for (int i = 0; i < TARGET_COUNT; ++i)
    {
        Target& t = targets[i];
        t.homeX = t.x = TARGETS[i].x;
        t.z = TARGETS[i].z;
        t.swing = TARGETS[i].swing;
        t.speed = TARGETS[i].speed;
        if (RemotePlayer* r = world.GetRemotePlayer(i + 1))
            r->SetReplayPose({ t.x, -1.0f, t.z }, TARGET_YAW, 0.0f, t.hp, true);
    }

    options.EnableLeave(true);
    options.SetLeaveLabel(UiText::RANGE_BACK);   // 「試合から抜ける」の代わりに「タイトルへ戻る」
    Input::SetWantCapture(true);                 // カーソルを画面の中に固定して隠す
}

RangeScene::~RangeScene()
{
    Input::SetWantCapture(false);   // タイトルではカーソルを返す
}

void RangeScene::SetBanner(const std::string& text, int dots)
{
    banner = text;
    bannerDots = dots;
    options.SetLeaveLabel(UiText::RANGE_STOP);   // 「タイトルへ戻る」の代わりに「マッチングをやめる」
}

void RangeScene::ResetStats()
{
    shots = hits = heads = kills = 0;
}

void RangeScene::UpdateTargets(float dt)
{
    for (int i = 0; i < TARGET_COUNT; ++i)
    {
        Target& t = targets[i];
        bool back = false;   // このフレームで戻った（走った速さに数えない）
        if (t.hp <= 0)
        {
            t.respawn -= dt;
            if (t.respawn <= 0.0f) { t.hp = 100; back = true; }
        }
        else if (t.swing > 0.0f)
        {
            // 決まった速さで左右に行き来する（横に動く相手のまね）
            t.x += t.dir * t.speed * dt;
            if (t.x > t.homeX + t.swing) { t.x = t.homeX + t.swing; t.dir = -1.0f; }
            if (t.x < t.homeX - t.swing) { t.x = t.homeX - t.swing; t.dir = 1.0f; }
        }
        // 倒れている間は HP 0 で置く（World::Draw は HP 0 の相手を描かない）
        if (RemotePlayer* r = world.GetRemotePlayer(i + 1))
            r->SetReplayPose({ t.x, -1.0f, t.z }, TARGET_YAW, 0.0f, t.hp, back);
    }
}

void RangeScene::StepTick()
{
    SimInput in{};
    // 左クリックは、1回離してから受け付ける。タイトルのボタンや設定画面を押したままのクリックで撃たないように
    const bool click = Input::KeyDown(VK_LBUTTON);
    if (!click) shootReady = true;
    if (options.IsOpen()) shootReady = false;
    // 設定画面を開いている間は、操作を受け付けない（シムは進める）
    if (!options.IsOpen())
    {
        if (Input::KeyDown('W'))        in.buttons |= BTN_FWD;
        if (Input::KeyDown('S'))        in.buttons |= BTN_BACK;
        if (Input::KeyDown('A'))        in.buttons |= BTN_LEFT;
        if (Input::KeyDown('D'))        in.buttons |= BTN_RIGHT;
        if (Input::KeyDown(VK_SPACE))   in.buttons |= BTN_JUMP;
        if (click && shootReady)        in.buttons |= BTN_SHOOT;
        if (Input::KeyDown('R'))        in.buttons |= BTN_RELOAD;
    }
    // カメラの向きを Angle16 に丸める（試合と同じ式。弾の向きはこの丸めた値から作る）
    const Vector3 f = camera.GetForward();
    const double yawRad = atan2((double)f.x, (double)f.z);
    double fy = (double)f.y;
    if (fy > 1.0) fy = 1.0; else if (fy < -1.0) fy = -1.0;
    const double pitchRad = asin(fy);
    in.yaw = (Angle16)(int32_t)llround(yawRad * (65536.0 / 6.283185307179586));
    in.pitch = (Angle16)(int32_t)llround(pitchRad * (65536.0 / 6.283185307179586));

    SimStep(simState, in, simWorld);
    // 射撃場では予備の弾が減らない（リロードで使った分を、毎 tick 戻す）
    weapon.reserve = GetWeaponDef(weapon.weaponId).startReserve;
    FireEvent fire = WeaponStep(weapon, in, simTick + 1);
    // 走りながら・跳びながらの弾はばらつく。サーバーがいないので、ここで決める
    const int32_t spread = Spread::Angle(simState);
    if (fire.fired && spread > 0) fire.dir = ShotDir(in.yaw, in.pitch, fire.recoil, VisualSpread(spread));

    // 撃とうとしたが弾が無い（押した瞬間だけ鳴らす）
    const bool shootNow = (in.buttons & BTN_SHOOT) != 0;
    if (shootNow && !prevShoot && weapon.ammo == 0 && weapon.reloadEndTick == 0)
        audio.Play("empty", 0.6f);
    prevShoot = shootNow;

    // リロードを始めたときに1回だけ鳴らす
    if (weapon.reloadEndTick != 0 && prevReloadEnd == 0) audio.Play("reload", 0.7f);
    prevReloadEnd = weapon.reloadEndTick;

    simTick++;

    if (fire.fired)
    {
        recoilTimer = RECOIL_TIME;
        muzzleTimer = MUZZLE_TIME;
        muzzleRoll = (float)(rand() % 628) * 0.01f;
        audio.Play("gunshot", 0.7f);
        world.GetBullets().emplace_back(MuzzleWorldPos(), ToVector(fire.dir), BULLET_SPEED, true);
        JudgeShot(fire);
    }
}

void RangeScene::JudgeShot(const FireEvent& fire)
{
    ++shots;

    // 出どころは自分の目、向きはシムが作った fire.dir（試合でサーバーが使う値と同じ）
    Fixed eyeY = simState.pos.y;
    eyeY += SimConst::EYE_HEIGHT;
    const float ox = simState.pos.x.ToFloat();
    const float oy = eyeY.ToFloat();
    const float oz = simState.pos.z.ToFloat();
    const float dx = fire.dir.x.ToFloat();
    const float dy = fire.dir.y.ToFloat();
    const float dz = fire.dir.z.ToFloat();

    // 的を1体ずつ、頭 → 胴の順に箱で調べ、遮蔽に隠れていなければ、いちばん手前の1体を選ぶ
    // （サーバーの Fps/ShotJudge と、GameScene::PredictHit と同じ手順）
    int   best = -1;
    float bestDist = 0.0f;
    bool  bestHead = false;
    for (int i = 0; i < TARGET_COUNT; ++i)
    {
        const Target& t = targets[i];
        if (t.hp <= 0) continue;
        const float px = t.x, py = -1.0f, pz = t.z;

        bool head = true;
        float d = Hitbox::RayHitDist(ox, oy, oz, dx, dy, dz, Hitbox::SHOT_MAX_DIST, Hitbox::HeadBox(px, py, pz));
        if (d < 0.0f)
        {
            head = false;
            d = Hitbox::RayHitDist(ox, oy, oz, dx, dy, dz, Hitbox::SHOT_MAX_DIST, Hitbox::BodyBox(px, py, pz));
        }
        if (d < 0.0f) continue;

        // 遮蔽。的の胴の真ん中までの間に箱があれば、当たらない
        const float vx = px - ox;
        const float vy = py + Hitbox::COVER_AIM_HEIGHT - oy;
        const float vz = pz - oz;
        const float distToTarget = sqrtf(vx * vx + vy * vy + vz * vz);
        bool blocked = false;
        for (const FxAABB& o : simWorld.obstacles)
        {
            const Hitbox::Box ob = { o.min.x.ToFloat(), o.min.y.ToFloat(), o.min.z.ToFloat(),
                                     o.max.x.ToFloat(), o.max.y.ToFloat(), o.max.z.ToFloat() };
            if (Hitbox::RayHitsBox(ox, oy, oz, dx, dy, dz, distToTarget, ob)) { blocked = true; break; }
        }
        if (blocked) continue;

        if (best < 0 || d < bestDist) { best = i; bestDist = d; bestHead = head; }
    }
    if (best < 0) return;   // 外れ

    ++hits;
    if (bestHead) ++heads;
    hitMarkTimer = 0.25f;
    hitMarkHead = bestHead;
    audio.Play("hit", 0.6f);

    // ダメージは武器の表から（試合と同じ値）
    const WeaponDef& def = GetWeaponDef(weapon.weaponId);
    Target& t = targets[best];
    t.hp -= bestHead ? def.headDamage : def.bodyDamage;
    if (t.hp <= 0)
    {
        t.hp = 0;
        t.respawn = RESPAWN_TIME;
        ++kills;
        killTimer = 0.8f;
        audio.Play("kill", 0.8f);
    }
}

void RangeScene::Update(float dt, Graphics& g)
{
    (void)g;
    options.Update(audio);
    // 設定画面の「タイトルへ戻る」が押された
    if (options.TakeLeaveRequest())
    {
        finished = true;
        return;
    }

    // F5 を押した瞬間に記録を消す（ほかの窓で押したキーは拾わない）
    const bool reset = !options.IsOpen() && Input::KeyDown(VK_F5) && GetForegroundWindow() == Input::GetWindow();
    if (reset && !prevReset) ResetStats();
    prevReset = reset;

    UpdateTargets(dt);

    // 60Hz の決まった刻みでシムを進める。窓のドラッグなどで止まった後は、250ms 分までにする
    simAccum += dt;
    if (simAccum > 0.25f) simAccum = 0.25f;
    while (simAccum >= TICK)
    {
        simAccum -= TICK;
        StepTick();
    }

    world.GetPlayer()->SetPosition(simState.pos.x.ToFloat(), simState.pos.y.ToFloat(), simState.pos.z.ToFloat());
    world.Update(dt, camera);   // 的の歩く動きと、曳光弾

    const Vector3 p = world.GetPlayerPosition();
    camera.SetPosition({ p.x, p.y + 1.5f, p.z });
    camera.Update(dt);
    feel.Update(dt, camera, simState, weapon, simTick + 1, true);

    // 聞き手＝カメラ
    const Vector3 lp = camera.GetPosition();
    const Vector3 lf = camera.GetForward();
    audio.SetListener({ lp.x, lp.y, lp.z }, { lf.x, lf.y, lf.z });

    // 自分の足音。直前と同じ番号を除いた4種から引くので、同じ音が続かない
    const float vx = simState.vel.x.ToFloat();
    const float vz = simState.vel.z.ToFloat();
    if (simState.onGround && sqrtf(vx * vx + vz * vz) > 2.0f)
    {
        footTimer -= dt;
        if (footTimer <= 0.0f)
        {
            footTimer = 0.34f;
            int i = rand() % 4;
            if (i >= lastStepIndex) ++i;
            lastStepIndex = i;
            char name[16];
            sprintf_s(name, "footstep_%02d", i + 1);
            audio.Play(name, 0.35f);
        }
    }
    else footTimer = 0.0f;

    // 弾が床・壁・箱に当たった所で着弾の音
    for (const Vector3& ip : world.GetImpacts())
        audio.Play3D("impact", { ip.x, ip.y, ip.z }, 0.5f);

    if (hitMarkTimer > 0.0f) hitMarkTimer -= dt;
    if (killTimer > 0.0f) killTimer -= dt;
    if (recoilTimer > 0.0f) recoilTimer -= dt;
    if (muzzleTimer > 0.0f) muzzleTimer -= dt;
}

Vector3 RangeScene::MuzzleWorldPos()
{
    const Vector3 cp = camera.GetPosition();
    Vector3 fwd = camera.GetForward();
    fwd.Normalize();
    Vector3 right = Vector3(0.0f, 1.0f, 0.0f).Cross(fwd);
    right.Normalize();
    return cp + fwd * 0.55f + right * 0.16f + Vector3(0.0f, -0.10f, 0.0f);
}

void RangeScene::Draw(Graphics& g)
{
    using namespace UiParts;

    // 影の深度パス → 空 → 世界（床・壁・箱・的・曳光弾）。GameScene と同じ順
    if (g.BeginShadowPass())
    {
        world.Draw(g, camera);
        g.EndShadowPass();
    }
    Sky::Draw(g, camera);
    world.Draw(g, camera);

    // 手前の銃（いつも最前面）と、銃口の光
    if (viewModel.IsLoaded())
    {
        using namespace DirectX;
        const float k = (recoilTimer > 0.0f) ? (recoilTimer / RECOIL_TIME) : 0.0f;
        const XMMATRIX localOffset =
            XMMatrixScaling(0.10f, 0.10f, 0.10f) *
            XMMatrixRotationY(-XM_PIDIV2 + 0.1f) *
            XMMatrixRotationX(-k * 0.12f) *
            XMMatrixTranslation(0.18f, -0.15f, 0.35f - k * 0.06f);
        const XMMATRIX camWorld = XMMatrixInverse(nullptr, camera.GetViewMatrix());
        g.ClearDepth();
        viewModel.Draw(g, camera, localOffset * camWorld, VIEWMODEL_FOV);
        if (muzzleTimer > 0.0f)
        {
            const Vector3 m = MuzzleWorldPos();
            g.ClearDepth();
            Billboard::Draw(g, camera, { m.x, m.y, m.z }, 0.22f, { 1.0f, 0.90f, 0.55f, 1.0f }, muzzleRoll);
        }
    }

    DebugRenderer::Render(g, camera);

    g.BeginHUD();
    g.HudCrosshair(feel.CrosshairGap(camera, g.GetAspectRatio()));
    const float cx = 640.0f, cy = 360.0f;

    // ヒットマーカー：照準を囲む4本の斜めの線。頭は橙、胴は白（GameScene と同じ形）
    if (hitMarkTimer > 0.0f)
    {
        const float a = hitMarkTimer / 0.25f;
        const DirectX::XMVECTORF32 c = hitMarkHead ? Rgba(1.0f * a, 0.35f * a, 0.2f * a, a) : Rgba(a, a, a, a);
        const float r0 = 8.0f, len = 10.0f, th = 2.5f;
        for (int i = 0; i < 4; ++i)
        {
            const float ang = DirectX::XM_PIDIV4 + i * DirectX::XM_PIDIV2;
            g.HudQuad(cx + cosf(ang) * (r0 + len * 0.5f), cy + sinf(ang) * (r0 + len * 0.5f), len, th, c, ang);
        }
    }

    // 倒したとき：大きめの X
    if (killTimer > 0.0f)
    {
        const float a = killTimer > 0.5f ? 1.0f : killTimer / 0.5f;
        const DirectX::XMVECTORF32 c = Rgba(1.0f * a, 0.25f * a, 0.25f * a, a);
        g.HudQuad(cx, cy, 26.0f, 3.5f, c, DirectX::XM_PIDIV4);
        g.HudQuad(cx, cy, 26.0f, 3.5f, c, -DirectX::XM_PIDIV4);
    }

    // 弾数（右下・右寄せ）。予備は減らないので、マガジンの中だけ出す
    const std::string ammo = std::to_string(weapon.ammo);
    const DirectX::XMFLOAT2 asz = g.HudMeasure(ammo, 1.0f);
    g.HudText(ammo, 1240.0f - asz.x, 654.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 1.0f);

    // リロードの進み（弾数の上）
    if (weapon.reloadEndTick != 0)
    {
        const uint32_t total = GetWeaponDef(weapon.weaponId).reloadTicks;
        const uint32_t remain = (weapon.reloadEndTick > simTick) ? (weapon.reloadEndTick - simTick) : 0;
        const float prog = (total > 0) ? 1.0f - (float)remain / (float)total : 1.0f;
        g.HudRect(1040.0f, 636.0f, 200.0f, 8.0f, Rgba(0.15f * 0.85f, 0.15f * 0.85f, 0.15f * 0.85f, 0.85f));
        g.HudRect(1040.0f, 636.0f, 200.0f * prog, 8.0f, Rgba(1.0f, 0.8f, 0.1f, 1.0f));
    }

    // 記録（左上）：見出し、命中、ヘッドショット、キル
    g.HudRect(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, Rgba(0.0f, 0.0f, 0.0f, 0.45f));
    g.HudText(UiText::RANGE_TITLE, PANEL_X + 16.0f, PANEL_Y + 6.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 0.8f);
    g.HudText(UiText::RangeHits(hits, shots), PANEL_X + 16.0f, PANEL_Y + 62.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.6f);
    g.HudText(UiText::RangeHeads(heads, hits), PANEL_X + 16.0f, PANEL_Y + 102.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.6f);
    g.HudText(UiText::RangeKills(kills), PANEL_X + 16.0f, PANEL_Y + 142.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.6f);
    // 今の速さ。まっすぐ撃てる速さまで落ちて、足が地面に着いている間は緑にする（逆キーで止まる練習の目安）
    const float speed = FxLength({ simState.vel.x, FX_ZERO, simState.vel.z }).ToFloat();
    const bool steady = simState.onGround && speed < SimConst::ACCURATE_SPEED.ToFloat();
    g.HudText(UiText::RangeSpeed(speed), PANEL_X + 16.0f, PANEL_Y + 182.0f,
        steady ? Rgba(0.4f, 1.0f, 0.5f, 1.0f) : Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.6f);

    // マッチングを待つ間：上の真ん中に「探しています」を出す。点の数で幅が変わらないように、点3つの幅で左端を決める
    if (!banner.empty())
    {
        const float scale = 0.6f;
        const float tw = g.HudMeasure(banner + "...", scale).x;
        const float left = (SCREEN_W - tw) * 0.5f;
        g.HudRect(left - 24.0f, 12.0f, tw + 48.0f, 44.0f, Rgba(0.0f, 0.0f, 0.0f, 0.55f));
        g.HudText(banner + std::string(bannerDots, '.'), left, 16.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), scale);
    }

    // 下の案内
    CenterText(g, banner.empty() ? UiText::RANGE_HINT : UiText::RANGE_HINT_WAIT, 676.0f, Rgba(0.7f, 0.72f, 0.78f, 1.0f), 0.5f);

    options.Draw(g);
    g.EndHUD();
}