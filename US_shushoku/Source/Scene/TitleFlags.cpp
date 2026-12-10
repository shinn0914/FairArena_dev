#include "Scene/TitleFlags.h"
#include <algorithm>
#include <cmath>
#include "Render/Graphics.h"
#include "World/Camera.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;

namespace
{
    constexpr float FLOOR_Y = -1.0f;
    constexpr float POLE_TOP = 4.6f;      ///< ポールの上の端
    constexpr float POLE_HALF = 0.06f;    ///< ポールの太さ（半分）
    constexpr float FLAG_TOP = 4.45f;     ///< 旗の上の端
    constexpr float FLAG_W = 2.6f;        ///< 旗の横（ポールから先まで）
    constexpr float FLAG_H = 1.6f;        ///< 旗の縦
    constexpr int   COLS = 20;            ///< 横に並べる質点の数
    constexpr int   ROWS = 12;            ///< 縦に並べる質点の数

    constexpr float STEP = 1.0f / 60.0f;  ///< 布を進める刻み
    constexpr int   ITERATIONS = 8;       ///< 1刻みでバネを繰り返す回数（多いほど伸びない）
    constexpr float DAMPING = 0.99f;      ///< 1刻みで残す速さの割合
    constexpr float GRAVITY = 9.8f;
    constexpr float SHEAR = 0.7f;         ///< せん断のバネ（斜め）の硬さ
    constexpr float BEND = 0.25f;         ///< 曲げのバネ（1つ飛ばし）の硬さ。柔らかいほど細かくしわが寄る

    constexpr float WIND_MIN = 4.0f;      ///< 風の速さ（m/s）。突風でこの間を行き来する
    constexpr float WIND_MAX = 9.0f;
    constexpr float WIND_PRESSURE = 3.0f; ///< 面に当たる風で、面の向きに押す強さ(1/s)
    constexpr float WIND_DRAG = 2.5f;     ///< 布をなでる風で、風下へ引く強さ(1/s)
    constexpr float WARMUP = 2.0f;        ///< 最初に動かしておく秒数

    const Vector4 BLUE(0.22f, 0.45f, 0.95f, 1.0f);
    const Vector4 RED(0.92f, 0.27f, 0.22f, 1.0f);
    const Vector4 WHITE(0.95f, 0.95f, 0.95f, 1.0f);
    const Vector4 POLE_COLOR(0.72f, 0.74f, 0.78f, 1.0f);
    const Vector4 FINIAL_COLOR(0.95f, 0.75f, 0.3f, 1.0f);

    struct FlagVertex { Vector3 position; Vector4 color; };

    /// 単位の箱（-1〜1）の36頂点。Obstacle と同じ並び（外から見て時計回り）
    const float CUBE[36][3] =
    {
        {-1,-1,-1}, {-1, 1,-1}, { 1, 1,-1}, {-1,-1,-1}, { 1, 1,-1}, { 1,-1,-1},
        {-1,-1, 1}, { 1, 1, 1}, {-1, 1, 1}, {-1,-1, 1}, { 1,-1, 1}, { 1, 1, 1},
        {-1,-1, 1}, {-1, 1, 1}, {-1, 1,-1}, {-1,-1, 1}, {-1, 1,-1}, {-1,-1,-1},
        { 1,-1,-1}, { 1, 1,-1}, { 1, 1, 1}, { 1,-1,-1}, { 1, 1, 1}, { 1,-1, 1},
        {-1, 1,-1}, {-1, 1, 1}, { 1, 1, 1}, {-1, 1,-1}, { 1, 1, 1}, { 1, 1,-1},
        {-1,-1, 1}, {-1,-1,-1}, { 1,-1,-1}, {-1,-1, 1}, { 1,-1,-1}, { 1,-1, 1},
    };
}

void TitleFlags::Initialize(Graphics& g)
{
    // ポール（灰色の箱）と、先の飾り（金色の箱）。描くときに大きさを変える
    std::vector<FlagVertex> box;
    for (const Vector4& color : { POLE_COLOR, FINIAL_COLOR })
        for (const auto& v : CUBE) box.push_back({ Vector3(v[0], v[1], v[2]), color });
    D3D11_BUFFER_DESC bd = {};
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = (UINT)(sizeof(FlagVertex) * box.size());
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = box.data();
    g.GetDevice()->CreateBuffer(&bd, &data, poleBuffer.ReleaseAndGetAddressOf());

    // 旗：四角1つに、表と裏の三角形を2つずつ（裏から見ても描かれるように）
    clothVertexCount = (UINT)((COLS - 1) * (ROWS - 1) * 12);
    D3D11_BUFFER_DESC cd = {};
    cd.Usage = D3D11_USAGE_DYNAMIC;
    cd.ByteWidth = (UINT)(sizeof(FlagVertex) * clothVertexCount);
    cd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    cd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    g.GetDevice()->CreateBuffer(&cd, nullptr, clothBuffer.ReleaseAndGetAddressOf());

    // 青は南（青チームが出る側）、赤は北。風は西から吹くので、旗は東へなびく
    const float xs[2] = { -8.0f, 5.4f };
    for (int team = 0; team < 2; ++team)
        for (float x : xs)
        {
            Flag f;
            f.pole = Vector3(x, FLOOR_Y, team == 0 ? -17.3f : 17.3f);
            f.color = (team == 0) ? BLUE : RED;
            Build(f);
            flags.push_back(std::move(f));
        }

    for (float t = 0.0f; t < WARMUP; t += STEP) Update(STEP);
}

void TitleFlags::Build(Flag& f)
{
    // 最初は、ポールから東へまっすぐ広げた形。ポール側の列（col 0）を留める
    const float dx = FLAG_W / (COLS - 1);
    const float dy = FLAG_H / (ROWS - 1);
    for (int r = 0; r < ROWS; ++r)
        for (int c = 0; c < COLS; ++c)
        {
            Particle q;
            q.pos = q.prev = Vector3(f.pole.x + c * dx, FLAG_TOP - r * dy, f.pole.z);
            q.accel = Vector3::Zero;
            q.pinned = (c == 0);
            f.p.push_back(q);
        }

    // バネ：構造（隣）・せん断（斜め）・曲げ（1つ飛ばし）
    auto add = [&](int r0, int c0, int r1, int c1, float k)
        {
            if (r1 >= ROWS || c1 < 0 || c1 >= COLS) return;
            const int a = r0 * COLS + c0, b = r1 * COLS + c1;
            f.springs.push_back({ a, b, (f.p[a].pos - f.p[b].pos).Length(), k });
        };
    for (int r = 0; r < ROWS; ++r)
        for (int c = 0; c < COLS; ++c)
        {
            add(r, c, r, c + 1, 1.0f);
            add(r, c, r + 1, c, 1.0f);
            add(r, c, r + 1, c + 1, SHEAR);
            add(r, c, r + 1, c - 1, SHEAR);
            add(r, c, r, c + 2, BEND);
            add(r, c, r + 2, c, BEND);
        }
}

Vector3 TitleFlags::WindAt(const Vector3& pos) const
{
    // 西から東へ。強さと向きはゆっくり揺れる（突風）。場所で少しずらして、旗の上を波が流れるようにする
    const float gust = 0.5f + 0.5f * sinf(time * 0.7f) * sinf(time * 0.23f + 1.3f);   // 0〜1
    const float speed = WIND_MIN + (WIND_MAX - WIND_MIN) * gust;
    const float angle = 0.25f * sinf(time * 0.17f);
    const float ripple = 1.0f + 0.3f * sinf(pos.x * 2.1f + pos.y * 1.3f - time * 7.0f);
    return Vector3(cosf(angle), 0.0f, sinf(angle)) * (speed * ripple)
        + Vector3(0.0f, 0.8f * sinf(pos.x * 1.7f - time * 5.0f), 0.0f);
}

void TitleFlags::Update(float dt)
{
    stepLeft += (std::min)(dt, 0.1f);
    while (stepLeft >= STEP)
    {
        time += STEP;
        for (Flag& f : flags) Step(f, STEP);
        stepLeft -= STEP;
    }
}

void TitleFlags::AddPressure(Flag& f, int a, int b, int c, float h)
{
    Particle& A = f.p[a];
    Particle& B = f.p[b];
    Particle& C = f.p[c];
    Vector3 n = (B.pos - A.pos).Cross(C.pos - A.pos);
    const float len = n.Length();
    if (len < 1e-8f) return;
    n /= len;

    // 面に当たる風（風と布の速さの差の、面に垂直な分）だけ、面の向きに押す（帆と同じ）。
    // 三角形の広さで重みをつけ、四角1つ分の広さあたりにそろえる
    const float cell = (FLAG_W / (COLS - 1)) * (FLAG_H / (ROWS - 1));
    const Vector3 v = ((A.pos - A.prev) + (B.pos - B.prev) + (C.pos - C.prev)) / (3.0f * h);
    const Vector3 rel = WindAt((A.pos + B.pos + C.pos) / 3.0f) - v;
    const Vector3 push = n * (n.Dot(rel) * WIND_PRESSURE * (len * 0.5f / cell) / 3.0f);
    A.accel += push;
    B.accel += push;
    C.accel += push;
}

void TitleFlags::Step(Flag& f, float h)
{
    // 加速度：重力と、布をなでる風（風下へ引く）
    for (Particle& q : f.p)
    {
        const Vector3 v = (q.pos - q.prev) / h;
        q.accel = Vector3(0.0f, -GRAVITY, 0.0f) + (WindAt(q.pos) - v) * WIND_DRAG;
    }
    // 面に当たる風。四角を2つの三角形に分けて足す
    for (int r = 0; r < ROWS - 1; ++r)
        for (int c = 0; c < COLS - 1; ++c)
        {
            const int i00 = r * COLS + c, i01 = i00 + 1, i10 = i00 + COLS, i11 = i10 + 1;
            AddPressure(f, i00, i01, i11, h);
            AddPressure(f, i00, i11, i10, h);
        }

    // ベルレ積分：次の位置＝今 ＋（今 − 前）× 減衰 ＋ 加速度 × 刻み²
    for (Particle& q : f.p)
    {
        if (q.pinned) continue;
        const Vector3 next = q.pos + (q.pos - q.prev) * DAMPING + q.accel * (h * h);
        q.prev = q.pos;
        q.pos = next;
    }

    // バネ：伸び縮みした分を、両端で半分ずつ戻す（留めた点は動かさない）。何回か繰り返す
    for (int it = 0; it < ITERATIONS; ++it)
        for (const Spring& s : f.springs)
        {
            Particle& A = f.p[s.a];
            Particle& B = f.p[s.b];
            if (A.pinned && B.pinned) continue;
            const Vector3 d = B.pos - A.pos;
            const float len = d.Length();
            if (len < 1e-6f) continue;
            const Vector3 corr = d * ((len - s.rest) / len * s.stiffness);
            if (A.pinned) B.pos -= corr;
            else if (B.pinned) A.pos += corr;
            else
            {
                A.pos += corr * 0.5f;
                B.pos -= corr * 0.5f;
            }
        }
}

Vector4 TitleFlags::QuadColor(const Flag& f, int row, int col) const
{
    // チームの色の地に、白い帯を横に1本。ポール側の2列は濃く（布を折り返して縫った所）
    if (col < 2)
    {
        Vector4 c = f.color * 0.65f;
        c.w = 1.0f;
        return c;
    }
    if (row == (ROWS - 1) / 2) return WHITE;
    return f.color;
}

void TitleFlags::Draw(Graphics& g, Camera& camera)
{
    if (!poleBuffer || !clothBuffer) return;

    // Obstacle と同じ描き方（影の深度パスでは、g が深度用のシェーダーを返す）
    auto ctx = g.GetContext();
    UINT stride = sizeof(FlagVertex), offset = 0;
    ctx->IASetInputLayout(g.GetInputLayout());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g.GetVertexShader(), nullptr, 0);
    ctx->PSSetShader(g.GetPixelShader(), nullptr, 0);
    ID3D11Buffer* cbuffer = g.GetConstantBuffer();
    ctx->VSSetConstantBuffers(0, 1, &cbuffer);
    Graphics::ConstantBuffer cb;
    cb.view = XMMatrixTranspose(camera.GetViewMatrix());
    cb.projection = XMMatrixTranspose(camera.GetProjectionMatrix(g.GetAspectRatio()));

    // ポールと先の飾り
    ctx->IASetVertexBuffers(0, 1, poleBuffer.GetAddressOf(), &stride, &offset);
    const float half = (POLE_TOP - FLOOR_Y) * 0.5f;
    for (const Flag& f : flags)
    {
        cb.world = XMMatrixTranspose(Matrix::CreateScale(POLE_HALF, half, POLE_HALF)
            * Matrix::CreateTranslation(f.pole.x, FLOOR_Y + half, f.pole.z));
        ctx->UpdateSubresource(cbuffer, 0, nullptr, &cb, 0, 0);
        ctx->Draw(36, 0);
        cb.world = XMMatrixTranspose(Matrix::CreateScale(0.11f) * Matrix::CreateTranslation(f.pole.x, POLE_TOP + 0.08f, f.pole.z));
        ctx->UpdateSubresource(cbuffer, 0, nullptr, &cb, 0, 0);
        ctx->Draw(36, 36);
    }

    // 旗：質点の位置はワールドの座標なので、world は単位行列。旗ごとに三角形を書き換えて描く
    cb.world = XMMatrixIdentity();
    ctx->UpdateSubresource(cbuffer, 0, nullptr, &cb, 0, 0);
    ctx->IASetVertexBuffers(0, 1, clothBuffer.GetAddressOf(), &stride, &offset);
    for (const Flag& f : flags)
    {
        D3D11_MAPPED_SUBRESOURCE ms;
        if (FAILED(ctx->Map(clothBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
        FlagVertex* v = (FlagVertex*)ms.pData;
        for (int r = 0; r < ROWS - 1; ++r)
            for (int c = 0; c < COLS - 1; ++c)
            {
                const Vector3& p00 = f.p[r * COLS + c].pos;
                const Vector3& p01 = f.p[r * COLS + c + 1].pos;
                const Vector3& p10 = f.p[(r + 1) * COLS + c].pos;
                const Vector3& p11 = f.p[(r + 1) * COLS + c + 1].pos;
                const Vector4 color = QuadColor(f, r, c);
                // 表
                *v++ = { p00, color }; *v++ = { p01, color }; *v++ = { p11, color };
                *v++ = { p00, color }; *v++ = { p11, color }; *v++ = { p10, color };
                // 裏（同じ三角形を逆回りに）
                *v++ = { p00, color }; *v++ = { p11, color }; *v++ = { p01, color };
                *v++ = { p00, color }; *v++ = { p10, color }; *v++ = { p11, color };
            }
        ctx->Unmap(clothBuffer.Get(), 0);
        ctx->Draw(clothVertexCount, 0);
    }
}