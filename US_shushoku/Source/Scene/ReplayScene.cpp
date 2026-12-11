/**
 * @file ReplayScene.cpp
 * @brief ReplayScene の実装（R3b）。
 */
#include "Scene/ReplayScene.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "App/AudioManager.h"
#include "App/GameSettings.h"
#include "App/Input.h"
#include "Link/AdminMessages.h"
#include "Render/Billboard.h"
#include "Render/Graphics.h"
#include "Render/Sky.h"
#include "Scene/TitleSounds.h"
#include "UI/UiParts.h"
#include "UI/UiText.h"

using namespace DirectX::SimpleMath;

namespace
{
    constexpr float SPEEDS[] = { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f };   ///< [ ] で選ぶ速さ
    constexpr int SPEED_COUNT = 5;
    constexpr double SKIP_MS = 5000.0;        ///< ← → で飛ばす長さ
    constexpr uint32_t MAX_GAP_MS = 100;      ///< これより空いた tick の間は補間しない（ラウンドの合間）
    constexpr size_t MAX_EVENT_FRAMES = 30;   ///< 1フレームでこれより多く進んだら、弾と音は出さない
    constexpr uint32_t KILL_FEED_MS = 5000;   ///< キルログに出しておく長さ（試合と同じ）
    constexpr int KILL_FEED_MAX = 5;
    constexpr double KILL_LEAD_MS = 2000.0;   ///< キルの印を押したら、その少し前から見せる
    constexpr float BULLET_SPEED = 250.0f;    ///< 曳光弾の速さ（GameScene と同じ）
    constexpr float RECOIL_TIME = 0.08f;      ///< 銃の跳ね上げが戻るまで（GameScene と同じ）
    constexpr float FLASH_TIME = 0.045f;      ///< 銃口が光っている時間（GameScene と同じ）
    constexpr float VIEWMODEL_FOV = 45.0f;
    constexpr float STEP_INTERVAL = 0.34f;    ///< 足音の間隔（GameScene と同じ）
    constexpr float FREE_SPEED = 8.0f;        ///< 自由なカメラの速さ（毎秒）
    constexpr float MIN_AGE = 0.3f;           ///< 開いてすぐのクリック・キーは拾わない
    constexpr float ANGLE = DirectX::XM_2PI / 65536.0f;   ///< Angle16 の値 → ラジアン
    constexpr float TL_X = 140.0f, TL_Y = 664.0f, TL_W = 1000.0f, TL_H = 8.0f;   ///< 時間の帯
    constexpr float SEAT_X = 40.0f, SEAT_Y = 110.0f, SEAT_W = 230.0f, SEAT_H = 40.0f;   ///< 左の席の一覧
    constexpr double TICK_MS = 1000.0 / 60.0;   ///< 1 tick（60 tick/秒）
    constexpr float DET_Y = TL_Y + TL_H + 2.0f;   ///< 検知の印（時間の帯の下）

    bool Hit(float x, float y, float w, float h, float mx, float my)
    {
        return mx >= x && mx <= x + w && my >= y && my <= y + h;
    }

    /// @brief 薄くした色（HUD は乗算済みアルファなので r・g・b にも a を掛ける）
    DirectX::XMVECTORF32 Fade(float r, float g, float b, float a)
    {
        return UiParts::Rgba(r * a, g * a, b * a, a);
    }

    /// @brief 2つの tick の間（割合 t）の、席 s の位置と向き（Angle16 の値）。b が無ければ a のまま
    void PoseOf(const ReplayData::Frame& a, const ReplayData::Frame* b, float t, int s, Vector3& pos, float& yaw, float& pitch)
    {
        const PlayerView& va = a.seat[s].view;
        pos = Vector3(va.x, va.y, va.z);
        yaw = va.yaw;
        pitch = (int16_t)va.pitch;
        if (!b || s >= b->seats) return;
        const PlayerView& vb = b->seat[s].view;
        pos = Vector3::Lerp(pos, Vector3(vb.x, vb.y, vb.z), t);
        yaw += (int16_t)(uint16_t)(vb.yaw - va.yaw) * t;   // 一周するので、近い回り方で
        pitch += ((int16_t)vb.pitch - (int16_t)va.pitch) * t;
    }

    /// @brief 検知の段の色（1 ありえない・2 疑わしい・3 数えるだけ）
    DirectX::XMVECTORF32 StageColor(int stage, float a)
    {
        return stage == 1 ? Fade(0.9f, 0.25f, 0.2f, a) : stage == 2 ? Fade(0.95f, 0.55f, 0.15f, a) : Fade(0.6f, 0.55f, 0.3f, a);
    }

    /// @brief 時刻の文字（「1:23」）
    std::string Clock(double ms)
    {
        const int s = (int)((ms < 0.0 ? 0.0 : ms) / 1000.0);
        char buf[16];
        sprintf_s(buf, "%d:%02d", s / 60, s % 60);
        return buf;
    }
}

ReplayScene::ReplayScene(Graphics& g, AudioManager& audioRef, ReplayData::Match&& m, const MatchRecords::Detail& d, bool file)
    : audio(audioRef), match(std::move(m)), detail(d), fromFile(file)
{
    mode = (GameMode)match.info.mode;
    seats = (std::min)((int)match.info.seats, (int)MAX_PLAYERS);
    for (const MatchRecords::Seat& s : detail.seats)
        if (s.me) mySeat = s.seat;
    for (const ReplayData::Detection& e : match.detections)   // 検知は管理者のファイルだけにある
        if (e.seat >= 0 && e.seat < MAX_PLAYERS) ++detectCount[e.seat];

    world.Initialize(g, MAX_PLAYERS);   // 4人とも相手として描く（TitleStage と同じ）
    viewModel.Load(g, "assets/Gun_model/OBJ/AssaultRifle_1.obj");
    Billboard::Initialize(g);
    Sky::Initialize(g);
    effects.Initialize(g);
    if (match.hasMap)
    {
        world.SetObstacles(match.map, g);
        effects.SetObstacles(match.map);
    }
    world.AssignRemotePlayers(-1, mode);
    for (int s = 0; s < seats; ++s)
        if (RemotePlayer* rp = world.GetRemotePlayer(s)) rp->SetAlly(IsAlly(s));   // 自分のチームを青に

    audio.StopMusic(TitleSounds::MUSIC_FADE_OUT);   // タイトルの曲は止めて、試合の音を聞く
    viewSeat = (mySeat >= 0 && mySeat < seats) ? mySeat : 0;   // 初めは自分の目から
    startMs = match.frames.front().ms;
    Seek(startMs);
    UpdateCamera();
}

void ReplayScene::Seek(double ms)
{
    nowMs = std::clamp(ms, startMs, (double)match.endMs);
    lastFrame = match.FrameAt((uint32_t)nowMs);
    world.GetBullets().clear();   // 飛んでいた弾と薬莢は持ち越さない
    effects.Clear();
    ApplyPose(true);
}

void ReplayScene::ApplyPose(bool jumped)
{
    // 今の時刻をはさむ2つの tick を、時刻の割合で補間する。合間で空いていれば前の tick のまま
    const size_t i = match.FrameAt((uint32_t)nowMs);
    const ReplayData::Frame& a = match.frames[i];
    const ReplayData::Frame* b = nullptr;
    if (i + 1 < match.frames.size() && nowMs > a.ms && match.frames[i + 1].ms - a.ms <= MAX_GAP_MS)
        b = &match.frames[i + 1];
    const float t = b ? (float)((nowMs - a.ms) / (double)(b->ms - a.ms)) : 0.0f;

    // その人に見えていたもの（R3c）：見ている人が画面に出していた tick（申告）の所に、ほかの人を置く。
    // 申告が無いときと、ラウンドの始まりより前にさかのぼるときは、本当の所のまま
    const ReplayData::Frame* sa = nullptr;
    const ReplayData::Frame* sb = nullptr;
    float st = 0.0f;
    seenMs = -1;
    if (seen && viewSeat >= 0 && viewSeat < a.seats && a.seat[viewSeat].viewBack != Replay::NO_VIEW)
    {
        const double back = a.seat[viewSeat].viewBack / (double)VIEW_TICK_ONE;
        const double tick = a.tick + (b ? t * (double)(b->tick - a.tick) : 0.0) - back;
        const size_t j = match.FrameAtTick(tick);
        const ReplayData::Frame& fa = match.frames[j];
        if (fa.tick <= tick && match.RoundAt(fa.ms) == match.RoundAt(a.ms))
        {
            sa = &fa;
            if (j + 1 < match.frames.size() && match.frames[j + 1].tick == fa.tick + 1) sb = &match.frames[j + 1];
            st = sb ? (float)(tick - fa.tick) : 0.0f;
            seenMs = (int)(back * TICK_MS + 0.5);
        }
    }

    for (int s = 0; s < seats && s < a.seats; ++s)
    {
        RemotePlayer* rp = world.GetRemotePlayer(s);
        if (!rp) continue;
        Vector3 pos;
        float yaw = 0.0f, pitch = 0.0f;
        PoseOf(a, b, t, s, pos, yaw, pitch);
        int hp = (a.seat[s].flags & Replay::SEAT_GONE) ? 0 : a.seat[s].view.hp;   // いない人は描かない
        truePos[s] = pos;
        trueAlive[s] = hp > 0;
        if (sa && s != viewSeat && s < sa->seats)
        {
            PoseOf(*sa, sb, st, s, pos, yaw, pitch);
            hp = (sa->seat[s].flags & Replay::SEAT_GONE) ? 0 : sa->seat[s].view.hp;
        }
        rp->SetReplayPose(pos, yaw * ANGLE, pitch * ANGLE, hp, jumped);
    }
}

void ReplayScene::PlayShots(size_t from, size_t to)
{
    for (size_t k = from + 1; k <= to && k < match.frames.size(); ++k)
    {
        const ReplayData::Frame& f = match.frames[k];
        for (int s = 0; s < seats && s < f.seats; ++s)
        {
            const PlayerView& v = f.seat[s].view;
            RemotePlayer* rp = world.GetRemotePlayer(s);
            if (!v.fired || !rp) continue;
            // 向きの式は GameScene と同じ（WeaponSim.h の AimDir）
            const float yaw = v.yaw * ANGLE;
            const float pitch = (int16_t)v.pitch * ANGLE;
            const Vector3 dir(sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch));
            const Vector3 eye(v.x, v.y + 1.5f, v.z);
            rp->OnFired();
            if (s == viewSeat)
            {
                // 目で見ている人の弾は、試合と同じく手前の銃から太く出し、銃を跳ねさせる
                world.GetBullets().emplace_back(ViewMuzzle(), dir, BULLET_SPEED, true);
                recoil = RECOIL_TIME;
            }
            else
            {
                world.GetBullets().emplace_back(eye, dir, BULLET_SPEED, false);
                effects.OnShot(rp->GetMuzzlePosition(), eye, dir, BULLET_SPEED);
            }
            audio.Play3D("gunshot", { eye.x, eye.y, eye.z }, 0.6f);
        }
    }
}

void ReplayScene::PlaySteps(float dt)
{
    // 足音：走っている人の所で、間隔ごとに5種から鳴らす（直前と同じ音は続けない。TitleStage と同じ）
    for (int s = 0; s < seats; ++s)
    {
        RemotePlayer* rp = world.GetRemotePlayer(s);
        if (!rp || rp->GetHP() <= 0 || rp->GetSpeed() <= 2.0f)
        {
            stepTimer[s] = 0.0f;
            continue;
        }
        if (stepTimer[s] == 0.0f) stepTimer[s] = STEP_INTERVAL * (0.25f + 0.25f * s);
        stepTimer[s] -= dt;
        if (stepTimer[s] > 0.0f) continue;
        stepTimer[s] = STEP_INTERVAL;
        int i = rand() % 4;
        if (i >= lastStep) ++i;
        lastStep = i;
        char name[16];
        sprintf_s(name, "footstep_%02d", i + 1);
        const Vector3 p = rp->GetPosition();
        audio.Play3D(name, { p.x, p.y, p.z }, 0.5f);
    }
    for (const Vector3& p : world.GetImpacts())
        audio.Play3D("impact", { p.x, p.y, p.z }, 0.3f);
}

void ReplayScene::Update(float dt, Graphics&)
{
    dt = (std::min)(dt, 0.1f);
    age += dt;
    const int seatBefore = viewSeat;
    const bool seenBefore = seen;
    HandleInput(dt);
    if (finished) return;
    if (viewSeat != seatBefore || seen != seenBefore) ApplyPose(true);   // 見えていたものは、誰の目かで変わる（止めていても置き直す）

    // 止めている間は、人も弾も止める（飛ばしたときの姿は Seek で置いてある）
    const float playDt = paused ? 0.0f : dt * SPEEDS[speedIndex];
    if (!paused)
    {
        const double before = nowMs;
        nowMs = (std::min)(nowMs + playDt * 1000.0, (double)match.endMs);
        if (nowMs >= match.endMs) paused = true;   // 終わりで止める
        for (const ReplayData::Round& r : match.rounds)   // ラウンドの始まりで、試合と同じ音
            if (before < r.startMs&& r.startMs <= nowMs) audio.Play("round_start", 0.5f);
        const size_t cur = match.FrameAt((uint32_t)nowMs);
        const bool skipped = cur > lastFrame + MAX_EVENT_FRAMES;
        if (cur > lastFrame && !skipped) PlayShots(lastFrame, cur);
        lastFrame = cur;
        ApplyPose(skipped);
        world.Update(playDt, camera);
        effects.Update(playDt);
        PlaySteps(playDt);
    }
    recoil = (std::max)(0.0f, recoil - playDt);
    UpdateCamera();
}

void ReplayScene::HandleInput(float dt)
{
    // マウスの動きは毎フレーム読んで捨てる（使うのは、自由なカメラで右ボタンを押している間だけ）
    LONG dx = 0, dy = 0;
    Input::GetMouseDelta(dx, dy);
    // ほかの窓で押したキーとクリックは拾わない（Input::KeyDown はほかの窓の分も拾う）
    const bool front = (GetForegroundWindow() == Input::GetWindow());
    const bool click = front && Input::KeyDown(VK_LBUTTON);
    const bool clicked = click && !prevClick;
    prevClick = click;
    if (!click) dragging = false;
    if (!front || age < MIN_AGE) return;

    for (const Input::TextEvent& e : Input::TextEvents())
    {
        if (e.ch == 0x1B) { finished = true; return; }   // Esc：戦績へ
        if (e.ch == L' ')
        {
            if (paused && nowMs >= match.endMs) Seek(startMs);   // 終わりで押したら頭から
            paused = !paused;
        }
        if (e.ch == L'[') speedIndex = (std::max)(0, speedIndex - 1);
        if (e.ch == L']') speedIndex = (std::min)(SPEED_COUNT - 1, speedIndex + 1);
        if (e.ch >= L'1' && e.ch < L'1' + seats) viewSeat = e.ch - L'1';
        if (e.ch == L'v' || e.ch == L'V') seen = !seen;   // その人に見えていたもの（R3c）
        if (e.ch == L'f' || e.ch == L'F')
        {
            if (viewSeat >= 0)
            {
                // 今の目の位置から、少し後ろの上へ引いて始める
                const Vector3 f = camera.GetForward();
                freePos = camera.GetPosition() - Vector3(f.x, 0.0f, f.z) * 3.0f + Vector3(0.0f, 1.5f, 0.0f);
                freeYaw = atan2f(f.x, f.z);
                freePitch = -0.35f;
                viewSeat = -1;
            }
            else viewSeat = (mySeat >= 0 && mySeat < seats) ? mySeat : 0;
        }
        if (e.key == VK_LEFT) Seek(nowMs - SKIP_MS);
        if (e.key == VK_RIGHT) Seek(nowMs + SKIP_MS);
        if (e.key == VK_HOME) Seek(startMs);
        if (e.key == VK_END) Seek(match.endMs);
    }

    // 自由なカメラ：右ボタンを押しながらマウスで向き、WASD で水平に、Q E で上下に動く
    if (viewSeat < 0)
    {
        if (Input::KeyDown(VK_RBUTTON))
        {
            const float sens = GameSettings::Get().mouseSensitivity;
            freeYaw += dx * sens;
            freePitch = std::clamp(freePitch - dy * sens, -1.5f, 1.5f);
        }
        const Vector3 forward(sinf(freeYaw), 0.0f, cosf(freeYaw));   // 0 が +Z、右回りに +X
        const Vector3 right(cosf(freeYaw), 0.0f, -sinf(freeYaw));
        Vector3 move;
        if (Input::KeyDown('W')) move += forward;
        if (Input::KeyDown('S')) move -= forward;
        if (Input::KeyDown('D')) move += right;
        if (Input::KeyDown('A')) move -= right;
        if (Input::KeyDown('E')) move.y += 1.0f;
        if (Input::KeyDown('Q')) move.y -= 1.0f;
        const float fast = Input::KeyDown(VK_SHIFT) ? 3.0f : 1.0f;
        freePos += move * (FREE_SPEED * fast * dt);
        freePos.y = std::clamp(freePos.y, -0.5f, 30.0f);
    }

    // 時間の帯：キルの印を押したらその少し前へ、帯を押したまま動かしたらその時刻へ。左の席を押したらその人の目へ。
    // 検知の印（管理者のファイル）を押したら、その少し前へ飛んで、検知された人の目へ
    float mx = 0.0f, my = 0.0f;
    if (!click || !UiParts::CursorToHud(mx, my)) return;
    if (clicked)
    {
        const int d = DetectionAt(mx, my);
        if (d >= 0)
        {
            Seek(match.detections[d].ms - KILL_LEAD_MS);
            if (match.detections[d].seat < seats) viewSeat = match.detections[d].seat;
            return;
        }
        for (const ReplayData::Kill& k : match.kills)
        {
            if (fabsf(TimelineX(k.ms) - mx) <= 4.0f && my >= TL_Y - 18.0f && my < TL_Y)
            {
                Seek(k.ms - KILL_LEAD_MS);
                return;
            }
        }
        if (Hit(TL_X - 6.0f, TL_Y - 6.0f, TL_W + 12.0f, TL_H + 18.0f, mx, my)) dragging = true;
        for (int s = 0; s < seats; ++s)
            if (Hit(SEAT_X, SEAT_Y + s * (SEAT_H + 6.0f), SEAT_W, SEAT_H, mx, my)) viewSeat = s;
    }
    if (dragging) Seek(startMs + std::clamp((mx - TL_X) / TL_W, 0.0f, 1.0f) * (match.endMs - startMs));
}

void ReplayScene::UpdateCamera()
{
    RemotePlayer* rp = (viewSeat >= 0) ? world.GetRemotePlayer(viewSeat) : nullptr;
    if (rp)
    {
        // その人の目（観戦と同じ）。体はカメラが中に入るので描かない
        world.HideRemote(viewSeat);
        const Vector3 p = rp->GetPosition();
        camera.SetPosition({ p.x, p.y + 1.5f, p.z });
        camera.SetLook(rp->GetYaw(), rp->GetPitch());
    }
    else
    {
        world.HideRemote(-1);
        camera.SetPosition(freePos);
        camera.SetLook(freeYaw, freePitch);
    }
    // 聞き手＝カメラ
    const Vector3 p = camera.GetPosition();
    const Vector3 f = camera.GetForward();
    audio.SetListener({ p.x, p.y, p.z }, { f.x, f.y, f.z });
}

Vector3 ReplayScene::ViewMuzzle() const
{
    Vector3 fwd = camera.GetForward();
    fwd.Normalize();
    Vector3 right = Vector3(0.0f, 1.0f, 0.0f).Cross(fwd);
    right.Normalize();
    return camera.GetPosition() + fwd * 0.55f + right * 0.16f + Vector3(0.0f, -0.10f, 0.0f);
}

void ReplayScene::Draw(Graphics& g)
{
    // TitleStage と同じ順：影の深度 → 空 → 会場とプレイヤーと弾
    if (g.BeginShadowPass())
    {
        world.Draw(g, camera);
        effects.DrawCasings(g, camera);
        g.EndShadowPass();
    }
    Sky::Draw(g, camera);
    effects.DrawCasings(g, camera);
    world.Draw(g, camera);
    for (int s = 0; s < seats; ++s)   // 銃口の光
    {
        RemotePlayer* rp = world.GetRemotePlayer(s);
        if (!rp || s == viewSeat || rp->GetHP() <= 0 || rp->GetMuzzleTimer() <= 0.0f) continue;
        const Vector3 m = rp->GetMuzzlePosition();
        Billboard::Draw(g, camera, { m.x, m.y, m.z }, 0.5f, { 1.0f, 0.85f, 0.45f, 1.0f }, rp->GetMuzzleRoll());
    }
    effects.DrawSparks(g, camera);

    // 見えていたものを出しているときは、本当の位置に光の印（壁の向こうでも見えるよう、深度を消してから描く）
    if (seenMs >= 0)
    {
        g.ClearDepth();
        for (int s = 0; s < seats; ++s)
        {
            if (s == viewSeat || !trueAlive[s]) continue;
            const Vector3& p = truePos[s];
            Billboard::Draw(g, camera, { p.x, p.y + 1.0f, p.z }, 0.7f,
                IsAlly(s) ? DirectX::XMFLOAT4{ 0.3f, 0.6f, 1.0f, 1.0f } : DirectX::XMFLOAT4{ 1.0f, 0.35f, 0.3f, 1.0f });
        }
    }

    // その人の目で見ているときは、試合と同じく手前に銃（倒れている間は出さない）
    RemotePlayer* watched = (viewSeat >= 0) ? world.GetRemotePlayer(viewSeat) : nullptr;
    if (watched && watched->GetHP() > 0 && viewModel.IsLoaded())
    {
        using namespace DirectX;
        const float k = recoil / RECOIL_TIME;
        const XMMATRIX local = XMMatrixScaling(0.10f, 0.10f, 0.10f) * XMMatrixRotationY(-XM_PIDIV2 + 0.1f)
            * XMMatrixRotationX(-k * 0.12f) * XMMatrixTranslation(0.18f, -0.15f, 0.35f - k * 0.06f);
        g.ClearDepth();
        viewModel.Draw(g, camera, local * XMMatrixInverse(nullptr, camera.GetViewMatrix()), VIEWMODEL_FOV);
        if (recoil > RECOIL_TIME - FLASH_TIME)
        {
            const Vector3 m = ViewMuzzle();
            g.ClearDepth();
            Billboard::Draw(g, camera, { m.x, m.y, m.z }, 0.22f, { 1.0f, 0.90f, 0.55f, 1.0f }, 0.0f);
        }
    }

    float mx = -1.0f, my = -1.0f;
    if (GetForegroundWindow() != Input::GetWindow() || !UiParts::CursorToHud(mx, my)) mx = my = -1.0f;
    g.BeginHUD();
    DrawHud(g, mx, my);
    g.EndHUD();
}

void ReplayScene::DrawHud(Graphics& g, float mx, float my)
{
    using namespace UiParts;
    const auto WHITE = Rgba(1.0f, 1.0f, 1.0f, 1.0f);
    const auto GRAY = Rgba(0.7f, 0.74f, 0.82f, 1.0f);
    const auto GOLD = Rgba(1.0f, 0.85f, 0.4f, 1.0f);
    const uint32_t now = (uint32_t)nowMs;
    const ReplayData::Frame& f = match.frames[match.FrameAt(now)];

    // 左上：リプレイ・モード・マップ・日時
    g.HudText(UiText::REP_TITLE, 40.0f, 14.0f, WHITE, 0.8f);
    if (fromFile)
    {
        // ファイルから（管理者）：試合の表が無いので、リプレイの中の番号と始まった時刻。検知のモードも
        char id[24];
        sprintf_s(id, "%016llx", (unsigned long long)match.info.sessionId);
        const char* modeText = mode == GameMode::Team ? UiText::REC_MODE_TEAM : mode == GameMode::FreeForAll ? UiText::REC_MODE_FFA : UiText::REC_MODE_DUEL;
        g.HudText(std::string(modeText) + "  " + UiText::RepMatchId(id) + "  " + MatchRecords::DateText(match.info.startUnixMs), 40.0f, 62.0f, GRAY, 0.42f);
        if (match.info.detectMode != Replay::DETECT_MODE_HIDDEN)
            g.HudText(UiText::RepDetectMode(match.info.detectMode), 40.0f, 84.0f, GRAY, 0.42f);
    }
    else
    {
        g.HudText(std::string(MatchRecords::ModeLabel(detail.mode)) + "  " + detail.map + "  " + MatchRecords::DateText(detail.endedAt),
            40.0f, 62.0f, GRAY, 0.42f);
    }

    // 上の真ん中：チームごとの取ったラウンド（自分のチームは青、ほかは赤）
    const auto score = match.ScoreAt(now);
    const int teams = RuleOf(mode).teams;
    const float bw = 150.0f, bh = 46.0f, gap = 8.0f;
    const float x0 = 640.0f - (teams * bw + (teams - 1) * gap) * 0.5f;
    for (int t = 0; t < teams && t < MAX_TEAMS; ++t)
    {
        std::string label;
        bool ally = false;
        for (int s = 0; s < seats; ++s)
        {
            if (TeamOf(mode, (uint8_t)s) != t) continue;
            label += (label.empty() ? "" : " / ") + NameOf(s);
            ally = ally || IsAlly(s);
        }
        const float x = x0 + t * (bw + gap);
        g.HudRect(x, 8.0f, bw, bh, ally ? Rgba(0.18f, 0.5f, 0.84f, 0.85f) : Rgba(0.84f, 0.27f, 0.23f, 0.85f));
        float ls = 0.4f;   // 長い名前は、箱に収まるまで小さくする
        const float lw = g.HudMeasure(label, ls).x;
        if (lw > bw - 8.0f) ls *= (bw - 8.0f) / lw;
        g.HudText(label, x + (bw - g.HudMeasure(label, ls).x) * 0.5f, 9.0f, WHITE, ls);
        const std::string num = std::to_string(score[t]);
        g.HudText(num, x + (bw - g.HudMeasure(num, 0.62f).x) * 0.5f, 22.0f, WHITE, 0.62f);
    }

    // その下：ラウンドと残り時間。合間と終わりは真ん中に大きく
    const int round = match.RoundAt(now);
    const bool inRound = !match.rounds.empty() && now <= match.rounds[round].endMs;
    std::string mid = UiText::RepRound(round + 1);
    if (inRound)
    {
        const int s = (f.roundRemainTicks + 59) / 60;   // 切り上げ（試合と同じ）
        char buf[16];
        sprintf_s(buf, "    %d:%02d", s / 60, s % 60);
        mid += buf;
    }
    CenterText(g, mid, 60.0f, WHITE, 0.55f);
    if (seen && viewSeat >= 0)   // その人に見えていたもの（R3c）
        CenterText(g, seenMs >= 0 ? UiText::RepSeen(NameOf(viewSeat), seenMs) : std::string(UiText::REP_SEEN_NONE), 92.0f, GOLD, 0.45f);
    if (!inRound)
    {
        const bool over = (round + 1 >= (int)match.rounds.size());
        CenterText(g, over ? std::string(UiText::REP_MATCH_END) : UiText::RepRoundEnd(round + 1), 240.0f, GOLD, 1.0f);
    }

    DrawSeats(g);
    DrawKillFeed(g);

    // 下の左：見ている人の名前・HP・弾（試合の画面と同じ所）。自由なカメラのときは操作
    if (viewSeat >= 0 && viewSeat < f.seats)
    {
        const Replay::SeatTick& st = f.seat[viewSeat];
        const bool away = (st.flags & Replay::SEAT_GONE) != 0;
        const int hp = away ? 0 : (std::min)((int)st.view.hp, 100);
        if (hp > 0) g.HudCrosshair();
        g.HudText(NameOf(viewSeat), 40.0f, 562.0f, viewSeat == mySeat ? GOLD : WHITE, 0.6f);
        const float ratio = hp / 100.0f;
        g.HudRect(38.0f, 598.0f, 324.0f, 26.0f, Rgba(0.0f, 0.0f, 0.0f, 0.6f));
        g.HudRect(40.0f, 600.0f, 320.0f, 22.0f, Rgba(0.15f, 0.15f, 0.15f, 0.85f));
        g.HudRect(40.0f, 600.0f, 320.0f * ratio, 22.0f, Rgba(1.0f - ratio, ratio, 0.15f, 1.0f));
        if (hp > 0)
        {
            // 弾倉の残り。リロード中は黄色
            const std::string ammo = std::to_string(st.ammo);
            const bool reloading = (st.flags & Replay::SEAT_RELOADING) != 0;
            g.HudText(ammo, 1240.0f - g.HudMeasure(ammo, 1.0f).x, 580.0f, reloading ? GOLD : WHITE, 1.0f);
        }
        else CenterText(g, away ? UiText::REP_AWAY : UiText::REP_DOWN, 300.0f, GRAY, 0.7f);
    }
    else
    {
        g.HudText(UiText::REP_FREE_CAM, 40.0f, 562.0f, WHITE, 0.6f);
        g.HudText(UiText::REP_FREE_KEYS, 40.0f, 604.0f, GRAY, 0.42f);
    }

    DrawTimeline(g, mx, my);
}

void ReplayScene::DrawSeats(Graphics& g)
{
    // 左：席の一覧。番号のキーかクリックで、その人の目へ。見ている人は金の枠
    using namespace UiParts;
    const ReplayData::Frame& f = match.frames[match.FrameAt((uint32_t)nowMs)];
    for (int s = 0; s < seats && s < f.seats; ++s)
    {
        const float x = SEAT_X, y = SEAT_Y + s * (SEAT_H + 6.0f);
        const bool away = (f.seat[s].flags & Replay::SEAT_GONE) != 0;
        const int hp = away ? 0 : (std::min)((int)f.seat[s].view.hp, 100);
        if (s == viewSeat) g.HudRect(x - 2.0f, y - 2.0f, SEAT_W + 4.0f, SEAT_H + 4.0f, Rgba(0.94f, 0.75f, 0.25f, 1.0f));
        g.HudRect(x, y, SEAT_W, SEAT_H, Rgba(0.05f, 0.06f, 0.08f, 0.85f));
        g.HudRect(x, y, 5.0f, SEAT_H, IsAlly(s) ? Rgba(0.35f, 0.6f, 1.0f, 1.0f) : Rgba(1.0f, 0.4f, 0.35f, 1.0f));
        const auto tc = hp > 0 ? Rgba(1.0f, 1.0f, 1.0f, 1.0f) : Rgba(0.45f, 0.47f, 0.52f, 1.0f);
        g.HudText(std::to_string(s + 1), x + 14.0f, y + 4.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 0.45f);
        g.HudText(NameOf(s), x + 40.0f, y + 4.0f, tc, 0.45f);
        if (away) g.HudText(UiText::REP_AWAY, x + SEAT_W - 50.0f, y + 6.0f, tc, 0.4f);
        if (fromFile && detectCount[s] > 0)   // 検知の数（管理者のファイル）
        {
            const std::string n = UiText::RepDetectCount(detectCount[s]);
            g.HudText(n, x + SEAT_W - 8.0f - g.HudMeasure(n, 0.34f).x, y + 18.0f, Rgba(1.0f, 0.6f, 0.2f, 1.0f), 0.34f);
        }
        g.HudRect(x + 40.0f, y + SEAT_H - 9.0f, (SEAT_W - 52.0f) * hp / 100.0f, 4.0f, Rgba(0.4f, 0.85f, 0.45f, 1.0f));
    }
}

void ReplayScene::DrawKillFeed(Graphics& g)
{
    // 右上：直前の5秒のキル（試合の画面と同じ形。新しいものが上、最後の 0.5 秒で薄くなる）。
    // つながりの知らせ（灰色）と、管理者のファイルでは検知（段の色）も混ぜる（R3c）
    const uint32_t now = (uint32_t)nowMs;
    const float w = 280.0f, h = 30.0f, x = 1260.0f - w, scale = 0.5f;
    struct Item { uint32_t ms; int type; size_t i; };   // type：0 キル・1 つながり・2 検知
    std::vector<Item> items;
    auto collect = [&](uint32_t ms, int type, size_t i) { if (ms <= now && now - ms < KILL_FEED_MS) items.push_back(Item{ ms, type, i }); };
    for (size_t i = 0; i < match.kills.size(); ++i) collect(match.kills[i].ms, 0, i);
    for (size_t i = 0; i < match.conns.size(); ++i) collect(match.conns[i].ms, 1, i);
    if (fromFile) for (size_t i = 0; i < match.detections.size(); ++i) collect(match.detections[i].ms, 2, i);
    std::stable_sort(items.begin(), items.end(), [](const Item& l, const Item& r) { return l.ms > r.ms; });
    int row = 0;
    for (const Item& it : items)
    {
        if (row >= KILL_FEED_MAX) break;
        const float age = (now - it.ms) / 1000.0f;
        const float a = (age > 4.5f) ? (5.0f - age) / 0.5f : 1.0f;
        const float y = 16.0f + row * (h + 6.0f);
        if (it.type != 0)
        {
            // つながり・検知の行：文が長ければ帯を左へ伸ばす（試合の画面と同じ）
            std::string text;
            DirectX::XMVECTORF32 band;
            if (it.type == 1)
            {
                const ReplayData::Conn& c = match.conns[it.i];
                text = UiText::ConnLine(NameOf(c.seat), c.state);
                band = Fade(0.24f, 0.26f, 0.31f, a);
            }
            else
            {
                const ReplayData::Detection& e = match.detections[it.i];
                text = UiText::RepDetectLine(NameOf(e.seat), e.kind, e.count, (e.flags & DETECT_LINE) != 0, (e.flags & DETECT_KICKED) != 0);
                band = StageColor(e.stage, a);
            }
            const float tw = g.HudMeasure(text, scale).x + 24.0f;
            const float cw = (tw > w) ? tw : w;
            g.HudRect(1260.0f - cw, y, cw, h, band);
            g.HudText(text, 1260.0f - cw + 12.0f, y + 1.0f, Fade(1.0f, 1.0f, 1.0f, a), scale);
            ++row;
            continue;
        }
        const ReplayData::Kill& k = match.kills[it.i];
        if (k.shooter == mySeat || k.target == mySeat)   // 自分が絡む行は金の枠
            g.HudRect(x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, Fade(0.94f, 0.75f, 0.25f, a));
        g.HudRect(x, y, w, h, IsAlly(k.shooter) ? Fade(0.18f, 0.5f, 0.84f, a) : Fade(0.84f, 0.27f, 0.23f, a));
        const auto white = Fade(1.0f, 1.0f, 1.0f, a);
        const std::string killer = NameOf(k.shooter), victim = NameOf(k.target);
        g.HudText(killer, x + 12.0f, y + 1.0f, white, scale);
        g.HudText(victim, x + w - 12.0f - g.HudMeasure(victim, scale).x, y + 1.0f, white, scale);
        const float gx = x + w * 0.5f - 24.0f, gy = y + 11.0f;   // 真ん中に銃の形
        g.HudRect(gx, gy, 30.0f, 6.0f, white);
        g.HudRect(gx + 30.0f, gy + 1.0f, 10.0f, 3.0f, white);
        g.HudRect(gx + 5.0f, gy + 6.0f, 6.0f, 7.0f, white);
        if (k.head) g.HudText(UiText::HEADSHOT, gx + 46.0f, y + 1.0f, Fade(1.0f, 0.84f, 0.66f, a), scale);
        ++row;
    }
}

void ReplayScene::DrawTimeline(Graphics& g, float mx, float my)
{
    using namespace UiParts;
    const auto WHITE = Rgba(1.0f, 1.0f, 1.0f, 1.0f);
    const auto GRAY = Rgba(0.7f, 0.74f, 0.82f, 1.0f);
    // 帯の下地。ラウンドの間は明るく、見終わった所は金
    g.HudRect(TL_X, TL_Y, TL_W, TL_H, Rgba(0.0f, 0.0f, 0.0f, 0.6f));
    for (const ReplayData::Round& r : match.rounds)
        g.HudRect(TimelineX(r.startMs), TL_Y, TimelineX(r.endMs) - TimelineX(r.startMs), TL_H, Rgba(0.35f, 0.38f, 0.45f, 0.95f));
    g.HudRect(TL_X, TL_Y + 2.0f, TimelineX(nowMs) - TL_X, TL_H - 4.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f));
    // ラウンドの始まりは白い縦線、キルは帯の上の印（倒した側の色。カーソルを乗せると大きく）
    for (const ReplayData::Round& r : match.rounds)
        g.HudRect(TimelineX(r.startMs) - 1.0f, TL_Y - 4.0f, 2.0f, TL_H + 8.0f, WHITE);
    for (const ReplayData::Kill& k : match.kills)
    {
        const float x = TimelineX(k.ms);
        const bool hot = fabsf(x - mx) <= 4.0f && my >= TL_Y - 18.0f && my < TL_Y;
        g.HudRect(x - 2.0f, TL_Y - (hot ? 16.0f : 12.0f), 4.0f, hot ? 12.0f : 8.0f,
            IsAlly(k.shooter) ? Rgba(0.35f, 0.6f, 1.0f, 1.0f) : Rgba(1.0f, 0.4f, 0.35f, 1.0f));
    }
    if (fromFile)   // 検知の印（帯の下。外す線を越えたものは長く）
    {
        for (const ReplayData::Detection& e : match.detections)
        {
            const float x = TimelineX(e.ms);
            const bool big = (e.flags & (DETECT_LINE | DETECT_KICKED)) != 0;
            g.HudRect(x - 2.0f, DET_Y, 4.0f, big ? 12.0f : 7.0f, StageColor(e.stage, 1.0f));
        }
    }
    g.HudRect(TimelineX(nowMs) - 3.0f, TL_Y - 5.0f, 6.0f, TL_H + 10.0f, WHITE);   // 今の所

    // 今の時刻（左）と長さ（右）、速さ（帯の右上）
    g.HudText(Clock(nowMs - startMs), 40.0f, TL_Y - 14.0f, WHITE, 0.5f);
    g.HudText(Clock(match.endMs - startMs), TL_X + TL_W + 16.0f, TL_Y - 14.0f, GRAY, 0.5f);
    std::string state = UiText::RepSpeed(SPEEDS[speedIndex]);
    if (paused) state = std::string(UiText::REP_PAUSED) + "    " + state;
    g.HudText(state, TL_X + TL_W - g.HudMeasure(state, 0.45f).x, TL_Y - 42.0f, paused ? Rgba(1.0f, 0.85f, 0.4f, 1.0f) : GRAY, 0.45f);
    // カーソルを帯に乗せたら、その時刻。検知の印の上なら、その中身
    const int d = DetectionAt(mx, my);
    if (d >= 0)
    {
        const ReplayData::Detection& e = match.detections[d];
        const std::string at = Clock(e.ms - startMs) + "  " +
            UiText::RepDetectLine(NameOf(e.seat), e.kind, e.count, (e.flags & DETECT_LINE) != 0, (e.flags & DETECT_KICKED) != 0);
        const float tx = std::clamp(mx - g.HudMeasure(at, 0.4f).x * 0.5f, 20.0f, 1260.0f - g.HudMeasure(at, 0.4f).x);
        g.HudText(at, tx, TL_Y - 40.0f, Rgba(1.0f, 0.7f, 0.35f, 1.0f), 0.4f);
    }
    else if (Hit(TL_X, TL_Y - 6.0f, TL_W, TL_H + 18.0f, mx, my))
    {
        const std::string at = Clock((mx - TL_X) / TL_W * (match.endMs - startMs));
        g.HudText(at, mx - g.HudMeasure(at, 0.4f).x * 0.5f, TL_Y - 40.0f, GRAY, 0.4f);
    }
    float ks = 0.4f;   // 操作の行は、画面の幅に収まるまで小さくする
    const float kw = g.HudMeasure(UiText::REP_KEYS, ks).x;
    if (kw > 1200.0f) ks *= 1200.0f / kw;
    CenterText(g, UiText::REP_KEYS, TL_Y + 22.0f, GRAY, ks);
}

std::string ReplayScene::NameOf(int seat) const
{
    // 戦績の表の名前（ログインした人は表示名、ボットは「ボット」）。表に無ければ、リプレイの名前かゲスト
    for (const MatchRecords::Seat& s : detail.seats)
    {
        if (s.seat != seat) continue;
        if (!s.name.empty()) return s.name;
        if (s.bot) return std::string(UiText::REC_BOT) + std::to_string(seat + 1);
        break;
    }
    if (seat >= 0 && seat < MAX_PLAYERS && match.names[seat][0])
        return std::string(match.names[seat], strnlen(match.names[seat], PLAYER_NAME_MAX));
    return UiText::GuestName(seat);
}

bool ReplayScene::IsAlly(int seat) const
{
    // 自分のチームを味方（青）にする。4人戦は自分だけ
    const int me = (mySeat >= 0) ? mySeat : 0;
    return TeamOf(mode, (uint8_t)seat) == TeamOf(mode, (uint8_t)me);
}

int ReplayScene::DetectionAt(float mx, float my) const
{
    if (!fromFile || my < TL_Y + TL_H || my > DET_Y + 14.0f) return -1;
    for (size_t i = 0; i < match.detections.size(); ++i)
        if (fabsf(TimelineX(match.detections[i].ms) - mx) <= 4.0f) return (int)i;
    return -1;
}

float ReplayScene::TimelineX(double ms) const
{
    const double length = (std::max)(1.0, match.endMs - startMs);
    return TL_X + TL_W * (float)std::clamp((ms - startMs) / length, 0.0, 1.0);
}