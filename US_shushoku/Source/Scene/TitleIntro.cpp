#include "Scene/TitleIntro.h"
#include <algorithm>
#include <cmath>
#include <string>
#include "Scene/TitleStage.h"
#include "Render/Graphics.h"
#include "UI/UiParts.h"
#include "UI/UiText.h"
#include "Net/GameMode.h"
#include "App/AudioManager.h"
#include "Scene/TitleSounds.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;

namespace
{
    // 時刻（秒）。暗転 0〜3 → 接続 3〜9 → 公平の待ち 9〜13 → ロゴ 13〜19 → 降りる 19〜23
    constexpr float ROUND_AT[2] = { 9.5f, 11.4f };   ///< 公平の待ちを見せる2回。入力が端末を出る時刻
    constexpr float LOGO_AT = 13.0f;                 ///< 粒が噴き出し始める
    constexpr float DIVE_AT = 19.0f;                 ///< カメラが降り始め、ロゴが上へ動き始める
    constexpr float LOGO_DONE = 15.0f;               ///< 粒がほぼロゴに集まりきる（「キーン」を鳴らす）

    constexpr int LATENCY_MS[4] = { 12, 38, 71, 95 };   ///< 席ごとの遅延（見せるための数字）
    constexpr float MAX_TRIP = 0.25f + 95.0f / 95.0f;   ///< いちばん遅い人の片道（秒）
    const Vector3 SERVER(0.0f, 7.0f, 0.0f);             ///< サーバー（会場の真ん中の上）

    constexpr float TEAM_RGB[2][3] = { { 0.29f, 0.64f, 1.0f }, { 1.0f, 0.36f, 0.32f } };   ///< 青・赤
    constexpr float WHITE_RGB[3] = { 1.0f, 1.0f, 1.0f };
    constexpr float GOLD_RGB[3] = { 1.0f, 0.9f, 0.59f };
    constexpr float SERVER_RGB[3] = { 0.35f, 0.67f, 1.0f };
    constexpr float RING_RGB[3] = { 0.59f, 0.78f, 1.0f };

    // ロゴ。メニューのロゴは TitleScene と同じ（上端 45・大きさ 2.6）
    constexpr float LOGO_TOP = 45.0f;
    constexpr float LOGO_SCALE = 2.6f;
    constexpr float BIG_SCALE = 3.5f;    ///< 真ん中で集まるときの大きさ
    constexpr float LOGO_STEP = 5.0f;    ///< 字の上の点を拾う間隔（HUD の画素）

    // 粒のバネ（半陰的オイラー法を 1/120 秒ずつ）
    constexpr float STEP = 1.0f / 120.0f;
    constexpr float SPRING_K = 55.0f;     ///< ばねの強さ
    constexpr float SPRING_DAMP = 6.5f;   ///< 減衰

    float Clamp01(float x) { return (std::min)(1.0f, (std::max)(0.0f, x)); }
    /// @brief a から b の間で、0 から 1 へなめらかに変わる
    float SmoothStep(float a, float b, float x)
    {
        const float q = Clamp01((x - a) / (b - a));
        return q * q * (3.0f - 2.0f * q);
    }
    float Lerp(float a, float b, float q) { return a + (b - a) * q; }

    /// @brief 3次ベジェ曲線。p0 から p3 へ、p1 と p2 の方へ引かれながら進む（u は 0〜1）
    Vector3 Bezier(const Vector3& p0, const Vector3& p1, const Vector3& p2, const Vector3& p3, float u)
    {
        const float v = 1.0f - u;
        return p0 * (v * v * v) + p1 * (3.0f * v * v * u) + p2 * (3.0f * v * u * u) + p3 * (u * u * u);
    }

    /// @brief i 番の端末からサーバーまでの片道（秒）。見せるための長さで、遅延が大きいほど長い
    float TripSec(int i) { return 0.25f + LATENCY_MS[i] / 95.0f; }
    /// @brief 公平の待ちで、全員の入力がそろい、サーバーが全員へ返す時刻
    float BurstAt(float round) { return round + MAX_TRIP + 0.15f; }
    /// @brief i 番の端末が、つなぐ（行って返る）のを始める時刻
    float HandshakeAt(int i) { return 4.4f + 0.5f * i; }
    /// @brief i 番の端末がつながった時刻（行きと返りに、片道の 1.1 倍ずつかける）
    float ConnectedAt(int i) { return HandshakeAt(i) + 2.0f * TripSec(i) * 1.1f; }
    /// @brief 今の公平の待ちの回（入力が端末を出た時刻）。まだなら -1
    float CurrentRound(float t)
    {
        float r = -1.0f;
        for (float at : ROUND_AT) if (at <= t) r = at;
        return r;
    }

    /// @brief 光を足す色。乗算済みアルファで a を 0 にすると、下の色に足される
    XMVECTORF32 Light(const float* rgb, float a) { return UiParts::Rgba(rgb[0] * a, rgb[1] * a, rgb[2] * a, 0.0f); }
    /// @brief ふつうに重ねる色（乗算済みなので rgb にも a を掛ける）
    XMVECTORF32 Paint(float r, float g, float b, float a) { return UiParts::Rgba(r * a, g * a, b * a, a); }
    XMVECTORF32 Paint(const float* rgb, float a) { return Paint(rgb[0], rgb[1], rgb[2], a); }

    /// @brief 3D の点を HUD の座標へ。カメラの後ろなら false
    bool ToHud(Graphics& g, const XMMATRIX& viewProj, const Vector3& p, Vector2& out)
    {
        const XMVECTOR clip = XMVector4Transform(XMVectorSet(p.x, p.y, p.z, 1.0f), viewProj);
        const float w = XMVectorGetW(clip);
        if (w < 0.1f) return false;
        const XMFLOAT2 h = g.NdcToHud(XMVectorGetX(clip) / w, XMVectorGetY(clip) / w);
        out = Vector2(h.x, h.y);
        return true;
    }

    /// @brief 太さ width の線（細い四角を回して置く）
    void Line(Graphics& g, const Vector2& a, const Vector2& b, float width, XMVECTORF32 color)
    {
        const Vector2 d = b - a;
        const float len = d.Length();
        if (len < 0.01f) return;
        g.HudQuad((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, len, width, color, atan2f(d.y, d.x));
    }

    /// @brief 輪（短い線を 48 本つなぐ）
    void Ring(Graphics& g, const Vector2& c, float r, float width, XMVECTORF32 color)
    {
        constexpr int N = 48;
        for (int k = 0; k < N; ++k)
        {
            const float a0 = XM_2PI * k / N;
            const float a1 = XM_2PI * (k + 1) / N;
            Line(g, c + Vector2(cosf(a0), sinf(a0)) * r, c + Vector2(cosf(a1), sinf(a1)) * r, width, color);
        }
    }

    /// @brief 四角の枠（太さ width）。真ん中が (cx, cy)
    void Frame(Graphics& g, float cx, float cy, float w, float h, float width, XMVECTORF32 color)
    {
        g.HudQuad(cx, cy - h * 0.5f, w, width, color, 0.0f);
        g.HudQuad(cx, cy + h * 0.5f, w, width, color, 0.0f);
        g.HudQuad(cx - w * 0.5f, cy, width, h, color, 0.0f);
        g.HudQuad(cx + w * 0.5f, cy, width, h, color, 0.0f);
    }

    /// @brief 線の上の u（0＝端末、1＝サーバー）の位置
    Vector2 Along(const Vector2* pts, float u)
    {
        const float f = Clamp01(u) * 40.0f;
        const int i = (std::min)(39, (int)f);
        return Vector2::Lerp(pts[i], pts[i + 1], f - i);
    }

    /// @brief 線の上を走る光。後ろに3つ尾を引く。dir は進む向き（+1 でサーバーへ、-1 で端末へ）
    void Pulse(Graphics& g, const Vector2* pts, float u, float dir, const float* rgb, float a)
    {
        for (int j = 0; j < 4; ++j)
        {
            const Vector2 p = Along(pts, u - dir * j * 0.025f);
            g.HudGlow(p.x, p.y, 9.0f - j * 1.5f, Light(rgb, (1.0f - j * 0.22f) * a));
        }
    }
}

TitleIntro::TitleIntro(Graphics& g, TitleStage& stageRef, AudioManager& audioRef)
    : stage(stageRef), audio(audioRef)
{
    // 端末は4人の出現地点の上。同じチームの2人は出現地点が 4m しか離れておらず、上から見ると端末と数字が重なるので、
    // 横（x）だけ3倍に広げて置く。線は、上から見て曲がっているのが分かるよう、4本とも同じ回る向きへ横にふくらませる
    for (int i = 0; i < 4; ++i)
    {
        team[i] = (TeamOf(stage.Mode(), (uint8_t)i) == 0) ? 0 : 1;
        const Vector3 spawn = stage.SpawnOf(i);
        terminal[i] = Vector3(spawn.x * 3.0f, spawn.y + 2.2f, spawn.z);
        Vector3 toServer = SERVER - terminal[i];
        toServer.y = 0.0f;
        toServer.Normalize();
        const Vector3 side(-toServer.z, 0.0f, toServer.x);   // サーバーへの向きに直角（水平）
        const Vector3 p1 = terminal[i] + side * 7.0f + Vector3(0.0f, 3.0f, 0.0f);
        const Vector3 p2 = SERVER + (terminal[i] - SERVER) * 0.4f + side * 4.0f + Vector3(0.0f, 4.0f, 0.0f);
        for (int k = 0; k <= 40; ++k)
            curve[i][k] = Bezier(terminal[i], p1, p2, SERVER, k / 40.0f);
    }

    // カメラの降り先：背景の試合の、場面の頭の位置（イントロの間、試合は止めてそこで待たせる）
    endPos = stage.GetCamera().GetPosition();
    endLook = stage.LookAtPoint();

    // 上から見る距離：会場の端から端（縦に ±23m）が入るよう、視野が広いほど近づける。
    // 投影行列の _22 は 1/tan(縦の視野の半分)
    XMFLOAT4X4 proj;
    XMStoreFloat4x4(&proj, stage.GetCamera().GetProjectionMatrix(g.GetAspectRatio()));
    topDist = 23.0f * proj._22;

    // ロゴの字の上の点（大きいロゴのとき）。ロゴの真ん中からの位置にしておく
    const XMFLOAT2 big = g.HudMeasure(UiText::GAME_TITLE, BIG_SCALE);
    finalHeight = g.HudMeasure(UiText::GAME_TITLE, LOGO_SCALE).y;
    for (const XMFLOAT2& p : g.HudTextPoints(UiText::GAME_TITLE, BIG_SCALE, LOGO_STEP))
        logoPoints.push_back(XMFLOAT2(p.x - big.x * 0.5f, p.y - big.y * 0.5f));

    ApplyCamera();
}

void TitleIntro::Update(float dt, Graphics& g)
{
    const float prev = time;
    time = (std::min)(LENGTH, time + (std::min)(dt, 0.1f));   // 窓のドラッグなどで止まっても、場面を飛ばさない
    PlaySounds(prev);
    ApplyCamera();

    // サーバーの HUD の位置。粒はここから噴き出す
    Camera& cam = stage.GetCamera();
    const XMMATRIX viewProj = cam.GetViewMatrix() * cam.GetProjectionMatrix(g.GetAspectRatio());
    Vector2 sv;
    if (ToHud(g, viewProj, SERVER, sv))
    {
        serverX = sv.x;
        serverY = sv.y;
    }

    // 粒は 1/120 秒ずつ進める（フレームの長さで、ばねの動きが変わらないように）
    if (!started && time >= LOGO_AT)
    {
        StartParticles(serverX, serverY);
        started = true;
        simTime = LOGO_AT;
    }
    while (started && simTime + STEP <= time)
    {
        StepParticles(simTime);
        simTime += STEP;
    }
}

void TitleIntro::PlaySounds(float prev)
{
    using namespace TitleSounds;
    // prev から今の時刻の間に来た時刻で、1回だけ鳴らす
    auto at = [&](float t) { return prev < t && t <= time; };

    for (int k = 1; k <= 3; ++k)   // サーバーの呼びかけの輪（1秒ごと）。低くした「ピッ」を、輪と一緒にだんだん大きく
        if (at((float)k)) audio.Play(PING, 0.1f * k, -1.0f);
    for (int i = 0; i < 4; ++i)    // 端末がつながった
        if (at(ConnectedAt(i))) audio.Play(CONNECT, 0.4f);
    for (float r : ROUND_AT)
    {
        for (int i = 0; i < 4; ++i)   // 入力がサーバーに着いた。遅い人ほど後に着くので、だんだん高く
            if (at(r + TripSec(i))) audio.Play(PING, 0.3f, -0.6f + 0.2f * i);
        if (at(BurstAt(r))) audio.Play(SYNC, 0.5f);   // 全員そろって、一斉に返す
    }
    if (at(LOGO_AT)) audio.Play(WHOOSH, 0.5f);    // 粒が噴き出す
    if (at(LOGO_DONE)) audio.Play(CHIME, 0.45f);  // ロゴができた
    if (at(DIVE_AT))
    {
        audio.Play(WHOOSH, 0.3f, -1.0f);           // カメラが降りる（低く、長く）
        audio.PlayMusic(MUSIC, MUSIC_VOLUME, MUSIC_FADE_IN);
    }
}

float TitleIntro::Dim() const
{
    // 真っ暗から 1.5 秒で、会場がうっすら見える（1割）まで。カメラが降りるときに明るくする
    const float base = 1.0f - 0.1f * SmoothStep(0.0f, 1.5f, time);
    return base * (1.0f - SmoothStep(19.5f, 22.5f, time));
}

float TitleIntro::MenuAlpha() const
{
    return SmoothStep(22.0f, LENGTH, time);
}

void TitleIntro::LogoTarget(float t, float& cx, float& cy, float& scale) const
{
    // 初めは画面の真ん中より少し上に大きく。DIVE_AT から 3.2 秒で、メニューのロゴの位置と大きさへ
    const float q = SmoothStep(DIVE_AT, DIVE_AT + 3.2f, t);
    cx = Graphics::HUD_W * 0.5f;
    cy = Lerp(Graphics::HUD_H * 0.45f, LOGO_TOP + finalHeight * 0.5f, q);
    scale = Lerp(1.0f, LOGO_SCALE / BIG_SCALE, q);
}

void TitleIntro::ApplyCamera()
{
    // 初めは、会場を斜め上から見下ろして、ゆっくり揺らす（見本の高さ 46m を、今の視野に合わせて縮める）
    const float k = topDist / 47.0f;
    auto top = [k](float t) { return Vector3(sinf(t * 0.05f) * 2.0f, 46.0f, 10.0f + cosf(t * 0.05f)) * k; };

    Vector3 pos = top(time);
    Vector3 look = Vector3::Zero;

    // DIVE_AT からは、3次ベジェで場面の頭の位置へ降りる。手前の上を通り、外側の少し高い所から入る。
    // 見る点も、会場の真ん中から場面の頭で見る点へ移す。最後は TitleStage のカメラとぴったり同じになる
    const float q = SmoothStep(DIVE_AT, LENGTH, time);
    if (q > 0.0f)
    {
        const Vector3 p0 = top(DIVE_AT);
        const Vector3 p1 = Vector3(0.0f, 40.0f, 26.0f) * k;
        Vector3 p2 = endLook + (endPos - endLook) * 1.4f;
        p2.y = endPos.y + 7.0f;
        pos = Bezier(p0, p1, p2, endPos, q);
        look = Vector3::Lerp(Vector3::Zero, endLook, q);
    }

    const Vector3 d = look - pos;
    Camera& cam = stage.GetCamera();
    cam.SetPosition(pos);
    cam.SetLook(atan2f(d.x, d.z), atan2f(d.y, sqrtf(d.x * d.x + d.z * d.z)));   // TitleStage と同じ式（0 が +Z）
}

float TitleIntro::Random()
{
    seed = seed * 16807 % 2147483647;   // パーク・ミラーの乱数。種が同じなら毎回同じ並び
    return (float)seed / 2147483647.0f;
}

void TitleIntro::StartParticles(float fromX, float fromY)
{
    // ロゴの点の数より3割多く出す。余りは最後にロゴから離れて散る
    const size_t n = logoPoints.size();
    if (n == 0) return;
    particles.resize(n + n * 3 / 10);
    for (size_t i = 0; i < particles.size(); ++i)
    {
        Particle& p = particles[i];
        const XMFLOAT2& at = logoPoints[i % n];
        p.extra = (i >= n);
        const float angle = -XM_PIDIV2 + (Random() - 0.5f) * 2.4f;   // 上へ、扇の形に噴き出す
        const float speed = (0.25f + Random() * 0.5f) * Graphics::HUD_W;
        p.x = fromX;
        p.y = fromY;
        p.vx = cosf(angle) * speed;
        p.vy = sinf(angle) * speed;
        p.ox = at.x + (p.extra ? (Random() - 0.5f) * 4.0f : 0.0f);
        p.oy = at.y + (p.extra ? (Random() - 0.5f) * 4.0f : 0.0f);
        p.born = LOGO_AT + Random() * 1.4f;
        p.detach = DIVE_AT + Random() * 0.8f;
        p.team = (int)(i % 2);
    }
}

void TitleIntro::StepParticles(float t)
{
    float cx, cy, scale;
    LogoTarget(t, cx, cy, scale);
    for (Particle& p : particles)
    {
        if (t < p.born) continue;   // まだ出ていない粒は、サーバーの所で待つ
        if (p.extra && t >= p.detach)
        {
            // 余りの粒：ロゴの外へ一押しして、ゆっくり落ちながら消える
            if (!p.kicked)
            {
                p.kicked = true;
                const float angle = atan2f(p.y - cy, p.x - cx) + (Random() - 0.5f);
                const float speed = (0.2f + Random() * 0.4f) * Graphics::HUD_W;
                p.vx += cosf(angle) * speed;
                p.vy += sinf(angle) * speed;
            }
            p.vx *= 1.0f - 1.2f * STEP;
            p.vy = p.vy * (1.0f - 1.2f * STEP) + 0.08f * Graphics::HUD_W * STEP;
        }
        else
        {
            // ばね：行き先へ引かれ（SPRING_K）、速さに比例して止められる（SPRING_DAMP）。速さを先に変えてから位置を進める
            const float tx = cx + p.ox * scale;
            const float ty = cy + p.oy * scale;
            p.vx += (SPRING_K * (tx - p.x) - SPRING_DAMP * p.vx) * STEP;
            p.vy += (SPRING_K * (ty - p.y) - SPRING_DAMP * p.vy) * STEP;
        }
        p.x += p.vx * STEP;
        p.y += p.vy * STEP;
    }
}

void TitleIntro::DrawHud(Graphics& g)
{
    Camera& cam = stage.GetCamera();
    const XMMATRIX viewProj = cam.GetViewMatrix() * cam.GetProjectionMatrix(g.GetAspectRatio());
    DrawNetwork(g, viewProj);
    DrawCaption(g);
    DrawLogo(g);

    // 飛ばし方（右下）。メニューが出てきたら消す
    const float a = 0.8f * SmoothStep(0.5f, 1.5f, time) * (1.0f - MenuAlpha());
    if (a > 0.0f)
    {
        const XMFLOAT2 size = g.HudMeasure(UiText::INTRO_SKIP, 0.5f);
        g.HudText(UiText::INTRO_SKIP, Graphics::HUD_W - 30.0f - size.x, Graphics::HUD_H - 24.0f - size.y,
            Paint(0.6f, 0.65f, 0.75f, a), 0.5f);
    }
}

void TitleIntro::DrawNetwork(Graphics& g, const XMMATRIX& viewProj)
{
    const float s = time;
    const float A = 1.0f - SmoothStep(14.0f, 16.5f, s);   // ロゴの粒が出てきたら、通信の絵は消していく
    if (A <= 0.0f) return;

    Vector2 sv;
    const bool svOk = ToHud(g, viewProj, SERVER, sv);
    const float round = CurrentRound(s);
    const float burst = (round >= 0.0f) ? BurstAt(round) : 1e9f;
    Vector2 inDir[4];   // 線がサーバーへ入ってくる向き（サーバーから端末の側へ）。周りの印をこの向きに置く

    // 線と、線の上を走る光（光は足して描く）
    for (int i = 0; i < 4; ++i)
    {
        inDir[i] = Vector2(cosf(-XM_PI * 0.75f + i * XM_PIDIV2), sinf(-XM_PI * 0.75f + i * XM_PIDIV2));   // 線が描けないとき
        Vector2 pts[41];
        bool ok = true;
        for (int k = 0; k <= 40 && ok; ++k) ok = ToHud(g, viewProj, curve[i][k], pts[k]);
        if (!ok) continue;
        inDir[i] = pts[36] - pts[40];
        inDir[i].Normalize();
        const float* rgb = TEAM_RGB[team[i]];

        // 端末からサーバーへ線が伸びる。つながったら太く明るくし、外側にぼんやりした光を重ねる
        const int n = (int)(SmoothStep(3.3f + 0.45f * i, 4.3f + 0.45f * i, s) * 40.0f);
        const bool on = (s >= ConnectedAt(i));
        for (int k = 0; k < n; ++k)
        {
            if (on)
            {
                Line(g, pts[k], pts[k + 1], 7.0f, Light(rgb, 0.14f * A));
                Line(g, pts[k], pts[k + 1], 2.2f, Light(rgb, 0.85f * A));
            }
            else Line(g, pts[k], pts[k + 1], 1.4f, Light(rgb, 0.35f * A));
        }

        // つなぐ：端末からサーバーへ（チームの色）、サーバーから端末へ（白）
        const float h = HandshakeAt(i);
        const float tr = TripSec(i) * 1.1f;
        if (s >= h && s < h + tr) Pulse(g, pts, (s - h) / tr, 1.0f, rgb, A);
        else if (s >= h + tr && s < h + 2.0f * tr) Pulse(g, pts, 1.0f - (s - h - tr) / tr, -1.0f, WHITE_RGB, A);

        // 公平の待ち：入力は遅延のぶん遅れて着く。全員そろったら、サーバーが全員へ同時に送り返す（金）
        for (float r : ROUND_AT)
        {
            const float u = (s - r) / TripSec(i);
            if (u >= 0.0f && u < 1.0f) Pulse(g, pts, u, 1.0f, rgb, A);
            const float v = (s - BurstAt(r)) / TripSec(i);
            if (v >= 0.0f && v < 1.0f) Pulse(g, pts, 1.0f - v, -1.0f, GOLD_RGB, A);
        }
    }

    // サーバー：光と、初めの3秒は呼びかける輪。全員の入力がそろった瞬間は、金の輪が広がる
    if (svOk)
    {
        const float a0 = SmoothStep(0.5f, 2.5f, s) * A;
        g.HudGlow(sv.x, sv.y, 64.0f, Light(SERVER_RGB, 0.55f * a0));
        if (s < 3.5f)
        {
            const float f = fmodf(s, 1.0f);
            Ring(g, sv, f * 64.0f, 1.5f, Light(RING_RGB, (1.0f - f) * 0.6f * a0));
        }
        if (s >= burst && s < burst + 0.6f)
        {
            const float q = (s - burst) / 0.6f;
            Ring(g, sv, q * 102.0f, 2.5f, Light(GOLD_RGB, (1.0f - q) * A));
        }
        g.HudQuad(sv.x, sv.y, 13.0f, 13.0f, Paint(0.88f, 0.94f, 1.0f, a0), XM_PIDIV4);   // サーバー（ひし形）

        // 周りの4つの印：その人の線が入ってくる所に置き、入力が着いたらチームの色で埋まる
        if (round >= 0.0f && s < 13.5f)
            for (int i = 0; i < 4; ++i)
            {
                const float x = sv.x + inDir[i].x * 25.6;
                const float y = sv.y + inDir[i].y * 25.6;
                if (s >= round + TripSec(i) && s < burst + 0.25f)
                    g.HudQuad(x, y, 9.0f, 9.0f, Paint(TEAM_RGB[team[i]], A), XM_PIDIV4);
                else
                    g.HudQuad(x, y, 8.0f, 8.0f, Paint(0.63f, 0.69f, 0.78f, 0.35f * A), XM_PIDIV4);
            }
    }

    // 端末：チームの色の枠の画面と台。つながったら遅延の数字を出す。サーバーから返ってきた瞬間は光る
    for (int i = 0; i < 4; ++i)
    {
        Vector2 tp;
        if (!ToHud(g, viewProj, terminal[i], tp)) continue;
        const float ap = SmoothStep(3.0f + 0.3f * i, 3.6f + 0.3f * i, s) * A;
        if (ap <= 0.0f) continue;
        const float* rgb = TEAM_RGB[team[i]];
        const bool flash = (round >= 0.0f && s >= burst + TripSec(i) && s < burst + TripSec(i) + 0.35f);
        constexpr float U = 30.0f;   // 端末の大きさの元（HUD の画素）
        g.HudGlow(tp.x, tp.y, U * (flash ? 2.6f : 1.7f), Light(rgb, (flash ? 0.7f : 0.3f) * ap));

        const float w = U * 1.3f;
        const float h = U * 0.85f;
        const float cy = tp.y - U * 0.125f;
        g.HudQuad(tp.x, cy, w, h, Paint(0.05f, 0.075f, 0.125f, ap), 0.0f);   // 画面
        Frame(g, tp.x, cy, w, h, 1.5f, Paint(rgb, ap));
        g.HudQuad(tp.x, tp.y + U * 0.4f, 1.5f, U * 0.2f, Paint(rgb, ap), 0.0f);   // 首
        g.HudQuad(tp.x, tp.y + U * 0.5f, U * 0.6f, 1.5f, Paint(rgb, ap), 0.0f);   // 台

        if (s >= ConnectedAt(i))
        {
            // 線は端末から横へ出るので、数字は端末のサーバー側（上の端末は下、下の端末は上）に置く
            const float la = ap * SmoothStep(ConnectedAt(i), ConnectedAt(i) + 0.3f, s);
            const std::string label = std::to_string(LATENCY_MS[i]) + " ms";
            const XMFLOAT2 size = g.HudMeasure(label, 0.45f);
            const bool below = !svOk || tp.y < sv.y;
            const float y = below ? tp.y + U * 0.62f : cy - h * 0.5f - 4.0f - size.y;
            g.HudText(label, tp.x - size.x * 0.5f, y,
                Paint(Lerp(rgb[0], 1.0f, 0.45f), Lerp(rgb[1], 1.0f, 0.45f), Lerp(rgb[2], 1.0f, 0.45f), la), 0.45f);
        }
    }
}

void TitleIntro::DrawCaption(Graphics& g)
{
    // 上の真ん中に、今していることを短い英語で
    const float s = time;
    const char* text = nullptr;
    float a = 0.0f;
    bool gold = false;
    bool dots = false;
    if (s >= 2.8f && s < 8.8f)
    {
        text = UiText::INTRO_CONNECTING;
        a = SmoothStep(2.8f, 3.3f, s);
        dots = true;
    }
    else if (s >= 8.8f && s < ROUND_AT[0])
    {
        text = UiText::INTRO_CONNECTED;
        a = 1.0f;
    }
    else if (s >= ROUND_AT[0] && s < 13.6f)
    {
        gold = (s >= BurstAt(CurrentRound(s)));
        text = gold ? UiText::INTRO_SYNCED : UiText::INTRO_FAIR;
        a = 1.0f - SmoothStep(13.0f, 13.6f, s);
    }
    if (!text || a <= 0.0f) return;

    // 後ろの点（1〜3個）が増えても字が動かないよう、点の無い幅で真ん中に置く
    constexpr float SCALE = 0.6f;
    const XMFLOAT2 size = g.HudMeasure(text, SCALE);
    std::string shown = text;
    if (dots) shown += std::string(1 + (int)(s * 2.0f) % 3, '.');
    g.HudText(shown, (Graphics::HUD_W - size.x) * 0.5f, 58.0f - size.y * 0.5f,
        gold ? Paint(1.0f, 0.85f, 0.4f, a) : Paint(0.78f, 0.84f, 0.92f, 0.9f * a), SCALE);
}

void TitleIntro::DrawLogo(Graphics& g)
{
    const float s = time;
    if (s < LOGO_AT) return;
    float cx, cy, scale;
    LogoTarget(s, cx, cy, scale);

    // 粒（光を足して描く）。チームの色からだんだん白くなり、最後は字と入れ替わる
    const float fade = SmoothStep(21.6f, LENGTH, s);
    const float size = (std::max)(1.5f, LOGO_STEP * 0.62f * scale);
    for (const Particle& p : particles)
    {
        if (s < p.born) continue;
        const float age = s - p.born;
        float a = (std::min)(1.0f, age * 4.0f) * (1.0f - fade);
        if (p.extra && s >= p.detach) a *= 1.0f - SmoothStep(p.detach, p.detach + 1.2f, s);
        if (a < 0.01f) continue;
        const float w = SmoothStep(0.3f, 2.6f, age);
        const float* c = TEAM_RGB[p.team];
        const float rgb[3] = { Lerp(c[0], 1.0f, w), Lerp(c[1], 0.98f, w), Lerp(c[2], 0.94f, w) };
        g.HudQuad(p.x, p.y, size, size, Light(rgb, a), 0.0f);
    }

    // 字。終わりには、メニューのロゴ（TitleScene）とぴったり同じ位置と大きさ・色になる
    if (fade > 0.0f)
    {
        const float sc = BIG_SCALE * scale;
        const XMFLOAT2 textSize = g.HudMeasure(UiText::GAME_TITLE, sc);
        g.HudLogoText(UiText::GAME_TITLE, cx - textSize.x * 0.5f, cy - textSize.y * 0.5f, Paint(1.0f, 1.0f, 1.0f, fade), sc, {}, 0.0f, 0.0f);
    }
}