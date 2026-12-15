#include "World/BulletFx.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <d3d11.h>
#include <wrl/client.h>
#include "Render/Graphics.h"
#include "Render/ShaderUtil.h"
#include "World/Camera.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;
using Microsoft::WRL::ComPtr;

namespace
{
    // 会場の内側（World が作る床と壁）
    const Vector3 ARENA_LO(-19.0f, -1.0f, -19.0f);
    const Vector3 ARENA_HI(19.0f, 5.0f, 19.0f);
    constexpr float SKY_DIST = 60.0f;         ///< 壁の上を越えた弾の線の長さ

    constexpr float TRAIL_TIME = 0.09f;       ///< 着いてから線が消えるまで(s)
    constexpr float OWN_FLY_TIME = 0.05f;     ///< 自分の弾が着くまでの長さの上限(s)。遠くを撃っても、弾痕がすぐ出る
    constexpr float STREAK_START = 0.5f;      ///< 自分の弾の光の筋が出始める所（画面で、銃口が 0、着弾点が 1）
    constexpr float STREAK_LENGTH = 0.28f;    ///< その筋の長さ（同じ数え方）
    constexpr float STREAK_END = 0.03f;       ///< 着いてから、筋が着弾点に吸い込まれて消えるまで(s)
    constexpr float TRAIL_PIXELS = 5.0f;      ///< 線の太さ（720p の画面での点の数）。離れても細くなりすぎない
    constexpr float FLASH_TIME = 0.08f;       ///< 着弾の光(s)
    constexpr float FLASH_SIZE = 0.55f;

    constexpr float MARK_SIZE = 0.34f;        ///< 弾痕の板の一辺。穴の直径はこの4分の1ほど
    constexpr float MARK_LIFE = 12.0f;        ///< 残す時間(s)
    constexpr float MARK_FADE = 2.0f;         ///< 最後に薄れていく時間(s)
    constexpr float MARK_HEAT = 0.7f;         ///< 赤く光っている時間(s)
    constexpr float MARK_LIFT = 0.01f;        ///< 面とちらつかないように浮かせる高さ
    constexpr size_t MAX_MARKS = 256;
    constexpr size_t MAX_GLOWS = 128;         ///< 1フレームに描く板の数の上限（1発で線が2枚、光が1枚）

    struct FxVertex { Vector3 pos; float u, v; Vector4 color; };

    // シェーダーと頂点バッファは全部の場面で共有する（Billboard と同じ）
    ComPtr<ID3D11Buffer> s_vb;
    ComPtr<ID3D11VertexShader> s_vs;
    ComPtr<ID3D11PixelShader> s_glowPS, s_markPS;
    ComPtr<ID3D11InputLayout> s_layout;
    ComPtr<ID3D11BlendState> s_add, s_alpha;
    ComPtr<ID3D11DepthStencilState> s_noWrite;
    ComPtr<ID3D11RasterizerState> s_noCull;
    bool s_ready = false;

    float Axis(const Vector3& v, int a) { return a == 0 ? v.x : a == 1 ? v.y : v.z; }
    void SetAxis(Vector3& v, int a, float value) { (a == 0 ? v.x : a == 1 ? v.y : v.z) = value; }

    /// @brief 四角形（左上・右上・左下・右下）を三角形2枚にして足す
    void AddQuad(std::vector<FxVertex>& out, const FxVertex& a, const FxVertex& b, const FxVertex& c, const FxVertex& d)
    {
        out.insert(out.end(), { a, b, c, c, b, d });
    }

    ComPtr<ID3D11BlendState> MakeBlend(ID3D11Device* dev, D3D11_BLEND src, D3D11_BLEND dest)
    {
        D3D11_BLEND_DESC bl = {};
        bl.RenderTarget[0].BlendEnable = TRUE;
        bl.RenderTarget[0].SrcBlend = src;
        bl.RenderTarget[0].DestBlend = dest;
        bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ComPtr<ID3D11BlendState> state;
        dev->CreateBlendState(&bl, state.GetAddressOf());
        return state;
    }
}

void BulletFx::Initialize(Graphics& g)
{
    if (s_ready) return;
    auto dev = g.GetDevice();

    ComPtr<ID3DBlob> blob;
    if (!ShaderUtil::CreateVS(dev, L"BillboardVS.hlsl", s_vs.ReleaseAndGetAddressOf(), blob.GetAddressOf())) return;
    if (!ShaderUtil::CreatePS(dev, L"BillboardPS.hlsl", s_glowPS.ReleaseAndGetAddressOf())) return;
    if (!ShaderUtil::CreatePS(dev, L"MarkPS.hlsl", s_markPS.ReleaseAndGetAddressOf())) return;

    const D3D11_INPUT_ELEMENT_DESC layout[] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    dev->CreateInputLayout(layout, 3, blob->GetBufferPointer(), blob->GetBufferSize(), s_layout.ReleaseAndGetAddressOf());

    // 毎フレーム中身を書き直す
    D3D11_BUFFER_DESC bd = {};
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    bd.ByteWidth = (UINT)(sizeof(FxVertex) * 6 * (std::max)(MAX_MARKS, MAX_GLOWS));
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    dev->CreateBuffer(&bd, nullptr, s_vb.ReleaseAndGetAddressOf());

    s_add = MakeBlend(dev, D3D11_BLEND_ONE, D3D11_BLEND_ONE);                     // 光は足すだけ
    s_alpha = MakeBlend(dev, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA);   // 弾痕は上に重ねる

    // 深度は読むが書かない。手前の物には隠れる
    D3D11_DEPTH_STENCIL_DESC ds = {};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    dev->CreateDepthStencilState(&ds, s_noWrite.ReleaseAndGetAddressOf());

    D3D11_RASTERIZER_DESC rs = {};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    rs.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rs, s_noCull.ReleaseAndGetAddressOf());

    s_ready = s_layout && s_vb && s_add && s_alpha && s_noWrite && s_noCull;
}

void BulletFx::Clear()
{
    tracers.clear();
    marks.clear();
    impacts.clear();
}

BulletFx::Hit BulletFx::FindWall(const Vector3& eye, const Vector3& dir) const
{
    Hit hit;
    hit.dist = 1e9f;

    // 会場の中から出る所：進む側の面のうち、いちばん近いもの
    for (int a = 0; a < 3; ++a)
    {
        const float d = Axis(dir, a), p = Axis(eye, a);
        if (fabsf(d) < 1e-6f) continue;
        const float t = ((d > 0.0f ? Axis(ARENA_HI, a) : Axis(ARENA_LO, a)) - p) / d;
        if (t >= hit.dist) continue;
        hit.dist = t;
        hit.axis = (a == 1 && d > 0.0f) ? -1 : a;   // 上の面は無い＝壁を越えて飛んでいく
        hit.sign = d > 0.0f ? -1.0f : 1.0f;         // 内側の面なので、進む向きと逆を向く
        hit.lo = ARENA_LO;
        hit.hi = ARENA_HI;
    }

    // 遮蔽物：それより手前で箱に入れば、そちらに当たる
    for (const Collision::AABB& b : boxes)
    {
        float in = 0.0f, out = hit.dist;
        int axis = -1;
        bool miss = false;
        for (int a = 0; a < 3 && !miss; ++a)
        {
            const float d = Axis(dir, a), p = Axis(eye, a);
            if (fabsf(d) < 1e-6f)
            {
                miss = p < Axis(b.min, a) || p > Axis(b.max, a);   // この軸に平行で、箱の幅の外
                continue;
            }
            float t0 = (Axis(b.min, a) - p) / d, t1 = (Axis(b.max, a) - p) / d;
            if (t0 > t1) std::swap(t0, t1);
            if (t0 > in) { in = t0; axis = a; }
            out = (std::min)(out, t1);
            miss = in > out;
        }
        if (miss || axis < 0) continue;   // axis が -1 のままなのは、箱の中から撃ったとき
        hit.dist = in;
        hit.axis = axis;
        hit.sign = Axis(dir, axis) > 0.0f ? -1.0f : 1.0f;
        hit.lo = b.min;
        hit.hi = b.max;
    }

    if (hit.axis < 0) hit.dist = SKY_DIST;
    return hit;
}

void BulletFx::Fire(const Vector3& eye, const Vector3& muzzle, const Vector3& dir, const Hit& hit, float speed, bool local)
{
    Tracer t;
    t.hit = hit;
    t.end = eye + dir * hit.dist;
    t.from = muzzle;
    t.speed = speed;
    t.local = local;

    // 弾は目から狙った所へ飛ぶが、線は銃口から出す。終わりを着弾点にそろえるので、線の先が本当の着弾点になる
    Vector3 path = t.end - muzzle;
    if (path.Dot(dir) <= 0.0f) { t.from = t.end; path = Vector3::Zero; }   // 壁に密着して撃つと、銃口が壁の向こうに出る
    t.length = path.Length();
    if (local) t.speed = (std::max)(speed, t.length / OWN_FLY_TIME);
    tracers.push_back(t);
}

void BulletFx::AddMark(const Tracer& t)
{
    if (marks.size() >= MAX_MARKS) marks.erase(marks.begin());   // いちばん古いものを消す
    Mark m;
    m.pos = t.end;
    m.hit = t.hit;
    m.seed = (float)(rand() % 1000) * 0.001f;
    marks.push_back(m);
}

void BulletFx::Update(float dt)
{
    impacts.clear();

    for (Mark& m : marks) m.age += dt;
    marks.erase(std::remove_if(marks.begin(), marks.end(),
        [](const Mark& m) { return m.age >= MARK_LIFE; }), marks.end());

    for (Tracer& t : tracers)
    {
        if (t.arrived) { t.after += dt; continue; }
        t.flown += t.speed * dt;
        if (t.flown < t.length) continue;
        t.flown = t.length;
        t.arrived = true;
        if (t.hit.axis < 0) continue;   // 人に当たった・空へ抜けた
        impacts.push_back(t.end);
        AddMark(t);
    }
    tracers.erase(std::remove_if(tracers.begin(), tracers.end(),
        [](const Tracer& t) { return t.after >= TRAIL_TIME; }), tracers.end());
}

void BulletFx::Draw(Graphics& g, Camera& camera)
{
    if (!s_ready || g.IsShadowPass() || (tracers.empty() && marks.empty())) return;

    const XMMATRIX view = camera.GetViewMatrix();
    const XMMATRIX proj = camera.GetProjectionMatrix(g.GetAspectRatio());
    XMFLOAT4X4 p;
    XMStoreFloat4x4(&p, proj);
    const float unitPerPixel = 1.0f / (360.0f * p._22);   // 1 離れた所で、画面の1点が何 unit か
    const Vector3 eye = camera.GetPosition();
    const Matrix toWorld = Matrix(view).Invert();
    const Vector3 right = toWorld.Right(), up = toWorld.Up();
    const Vector3 forward = toWorld.Backward();   // SimpleMath は右手系の名前なので、Backward が左手系の前

    // --- 弾痕 ---
    std::vector<FxVertex> markV, glowV;
    markV.reserve(marks.size() * 6);
    for (const Mark& m : marks)
    {
        const int n = m.hit.axis, a = (n + 1) % 3, b = (n + 2) % 3;
        const float half = MARK_SIZE * 0.5f;
        const float ca = Axis(m.pos, a), cb = Axis(m.pos, b);
        // 箱の角では、面からはみ出す分を切る
        const float a0 = (std::max)(ca - half, Axis(m.hit.lo, a)), a1 = (std::min)(ca + half, Axis(m.hit.hi, a));
        const float b0 = (std::max)(cb - half, Axis(m.hit.lo, b)), b1 = (std::min)(cb + half, Axis(m.hit.hi, b));
        const float heat = (std::max)(0.0f, 1.0f - m.age / MARK_HEAT);
        const float alpha = (std::min)(1.0f, (MARK_LIFE - m.age) / MARK_FADE);
        const Vector4 color(heat * heat, m.seed, 0.0f, alpha);
        auto corner = [&](float pa, float pb)
            {
                FxVertex v;
                SetAxis(v.pos, n, Axis(m.pos, n) + m.hit.sign * MARK_LIFT);
                SetAxis(v.pos, a, pa);
                SetAxis(v.pos, b, pb);
                v.u = (pa - ca + half) / MARK_SIZE;
                v.v = (pb - cb + half) / MARK_SIZE;
                v.color = color;
                return v;
            };
        AddQuad(markV, corner(a0, b1), corner(a1, b1), corner(a0, b0), corner(a1, b0));
    }

    // --- 線と着弾の光 ---
    for (const Tracer& t : tracers)
    {
        if (glowV.size() >= (MAX_GLOWS - 3) * 6) break;
        const float flown = t.length > 1e-4f ? t.flown / t.length : 1.0f;   // どこまで飛んだか（0〜1）
        Vector3 from = t.from;
        Vector3 head = from + (t.end - from) * flown;
        float alpha = 0.9f * (1.0f - t.after / TRAIL_TIME);
        float tailV = 0.85f;   // 根元の明るさ。0.5 がいちばん明るく、1 で消える
        if (t.local)
        {
            // 自分の弾は、線を全部見せるとレーザーのように見える。着弾点の手前だけを、短い光の筋が走る形にする。
            // 着弾点を銃口と同じ近さへ引き寄せて（画面での位置は変わらない）、画面の上で一定の速さと長さにする
            const float nearDepth = (gunMuzzle - eye).Dot(forward), depth = (t.end - eye).Dot(forward);
            const Vector3 goal = eye + (t.end - eye) * (nearDepth / (std::max)(depth, nearDepth));
            const float x = t.arrived ? 1.0f + STREAK_LENGTH * t.after / STREAK_END
                : STREAK_START + (1.0f - STREAK_START) * flown;
            const float a = (std::min)(1.0f, (std::max)(STREAK_START, x - STREAK_LENGTH)), b = (std::min)(1.0f, x);
            from = gunMuzzle + (goal - gunMuzzle) * a;
            head = gunMuzzle + (goal - gunMuzzle) * b;
            alpha = 0.9f;
            tailV = 1.0f;
        }
        Vector3 side = (head - from).Cross(from - eye);
        if (side.LengthSquared() > 1e-10f)
        {
            side.Normalize();
            // 画面での太さがそろうように、端ごとに遠いほど太くする
            const Vector3 sFrom = side * (TRAIL_PIXELS * unitPerPixel * (from - eye).Length() * 0.5f);
            const Vector3 sHead = side * (TRAIL_PIXELS * unitPerPixel * (head - eye).Length() * 0.5f);
            const Vector4 color(1.0f, 0.85f, 0.45f, alpha);
            // BillboardPS は uv の真ん中がいちばん明るい。v を tailV→0.5 にして、根元は薄く、先は明るくする
            // 先と根元で太さが違う板を1枚で描くと、明るい真ん中が三角形の継ぎ目で折れて、曲がって見える。
            // 真ん中の線で左右2枚に分ければ、真ん中はまっすぐになる
            const FxVertex headMid{ head, 0.5f, 0.5f, color }, fromMid{ from, 0.5f, tailV, color };
            AddQuad(glowV, { head - sHead, 0.0f, 0.5f, color }, headMid, { from - sFrom, 0.0f, tailV, color }, fromMid);
            AddQuad(glowV, { head + sHead, 1.0f, 0.5f, color }, headMid, { from + sFrom, 1.0f, tailV, color }, fromMid);
        }
        if (t.arrived && t.hit.axis >= 0 && t.after < FLASH_TIME)
        {
            Vector3 c = t.end;
            SetAxis(c, t.hit.axis, Axis(c, t.hit.axis) + t.hit.sign * 0.05f);
            const Vector3 r = right * (FLASH_SIZE * 0.5f), u = up * (FLASH_SIZE * 0.5f);
            const Vector4 color(1.0f, 0.85f, 0.55f, 1.0f - t.after / FLASH_TIME);
            AddQuad(glowV, { c - r + u, 0.0f, 0.0f, color }, { c + r + u, 1.0f, 0.0f, color },
                { c - r - u, 0.0f, 1.0f, color }, { c + r - u, 1.0f, 1.0f, color });
        }
    }

    // --- まとめて描く ---
    auto ctx = g.GetContext();
    Graphics::ConstantBuffer cb;
    cb.world = XMMatrixIdentity();   // 頂点はもうワールド座標
    cb.view = XMMatrixTranspose(view);
    cb.projection = XMMatrixTranspose(proj);
    ID3D11Buffer* cbuf = g.GetConstantBuffer();
    ctx->UpdateSubresource(cbuf, 0, nullptr, &cb, 0, 0);
    ctx->VSSetConstantBuffers(0, 1, &cbuf);
    const UINT stride = sizeof(FxVertex), offset = 0;
    ctx->IASetInputLayout(s_layout.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetVertexBuffers(0, 1, s_vb.GetAddressOf(), &stride, &offset);
    ctx->VSSetShader(s_vs.Get(), nullptr, 0);
    ctx->RSSetState(s_noCull.Get());
    ctx->OMSetDepthStencilState(s_noWrite.Get(), 0);

    auto drawAll = [&](const std::vector<FxVertex>& v, ID3D11PixelShader* ps, ID3D11BlendState* blend)
        {
            D3D11_MAPPED_SUBRESOURCE map;
            if (v.empty() || FAILED(ctx->Map(s_vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return;
            std::memcpy(map.pData, v.data(), sizeof(FxVertex) * v.size());
            ctx->Unmap(s_vb.Get(), 0);
            ctx->PSSetShader(ps, nullptr, 0);
            ctx->OMSetBlendState(blend, nullptr, 0xffffffff);
            ctx->Draw((UINT)v.size(), 0);
        };
    drawAll(markV, s_markPS.Get(), s_alpha.Get());
    drawAll(glowV, s_glowPS.Get(), s_add.Get());

    // 後の描画に影響しないよう、既定へ戻す
    ctx->RSSetState(nullptr);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(nullptr, 0);
}