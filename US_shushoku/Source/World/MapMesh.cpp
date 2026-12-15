/**
 * @file MapMesh.cpp
 * @brief MapMesh の実装。
 */
#include "World/MapMesh.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <SimpleMath.h>
#include "App/GameSettings.h"
#include "Net/Packets.h"   // MAX_OBSTACLES
#include "Render/Graphics.h"
#include "Render/ShaderUtil.h"
#include "World/Camera.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;
using Microsoft::WRL::ComPtr;

namespace
{
    // 会場の大きさ（当たりは MoveSim の壁と BulletFx の ARENA と同じ）
    constexpr float ARENA = 19.0f;
    constexpr float FLOOR_Y = -1.0f;
    constexpr float WALL_TOP = 5.0f;
    constexpr float WALL_THICK = 2.0f;

    /// @brief 材質の番号。MapLight.hlsli と同じ
    enum Material { FLOOR, PLASTER, STONE, CRATE, STEP, METAL, BUILDING };

    /// @brief 先頭の2つは、影の深度パスで使う共有の頂点の形（Graphics::GetInputLayout）と同じ並び
    struct MapVertex
    {
        Vector3 pos;
        Vector4 face;     ///< 面の上での位置と、面の大きさ（m）
        Vector3 normal;
        float   material;
        float   seed;     ///< 色むらの種
        Vector2 atlas;    ///< 焼いた画像の中の位置（0〜1）
    };
    struct BoxParams { XMFLOAT4 rect[MAX_OBSTACLES]; XMFLOAT4 count; };

    // シェーダーは全部の場面で共有する（BulletFx と同じ）
    ComPtr<ID3D11VertexShader> s_vs;
    ComPtr<ID3D11PixelShader>  s_ps;                    ///< 描画「きれい」
    ComPtr<ID3D11PixelShader>  s_fastPS, s_bakePS;      ///< 描画「速い」と、その画像を焼くもの
    ComPtr<ID3D11VertexShader> s_bakeVS;
    ComPtr<ID3D11InputLayout>  s_layout;
    ComPtr<ID3D11ShaderResourceView> s_noise;
    ComPtr<ID3D11SamplerState>       s_noiseSampler, s_bakedSampler;

    constexpr UINT BAKE_PAD = 8;          ///< 焼いた画像で、面と面の間に空ける点の数（隣の色がにじまないように）
    constexpr UINT BAKE_MIPS = 5;         ///< 縮小した画像の枚数。余白で守れる所まで
    constexpr UINT BAKE_MAX = 16384;      ///< 画像の一辺の上限（DirectX 11 の決まり）

    /// @brief 焼くときの細かさ（1m あたりの点の数）。近くで見る物ほど細かくする
    float BakeDensity(int material)
    {
        if (material == BUILDING) return 24.0f;
        if (material == PLASTER) return 48.0f;
        return (material == FLOOR) ? 64.0f : 96.0f;
    }

    /// @brief 描画の設定に合うシェーダーを用意する。使わない方はコンパイルしない（起動を遅くしないため）
    bool PreparePixelShader(ID3D11Device* dev, bool fast)
    {
        if (!fast) return s_ps || ShaderUtil::CreatePS(dev, L"MapPS.hlsl", s_ps.ReleaseAndGetAddressOf());
        if (s_fastPS) return true;
        return ShaderUtil::CreateVS(dev, L"MapBakeVS.hlsl", s_bakeVS.ReleaseAndGetAddressOf())
            && ShaderUtil::CreatePS(dev, L"MapBakePS.hlsl", s_bakePS.ReleaseAndGetAddressOf())
            && ShaderUtil::CreatePS(dev, L"MapFastPS.hlsl", s_fastPS.ReleaseAndGetAddressOf());
    }

    /// @brief ノイズに使う乱数の表を作る。端どうしがつながるので、どの位置でも引ける
    void CreateNoise(ID3D11Device* dev)
    {
        constexpr UINT SIZE = 256;   // MapPattern.hlsli の Noise と同じ
        std::vector<uint8_t> dots(SIZE * SIZE);
        std::mt19937 rng(1);         // 種を決めて、いつも同じ模様にする
        for (uint8_t& d : dots) d = (uint8_t)(rng() >> 24);

        D3D11_TEXTURE2D_DESC td = {};
        td.Width = td.Height = SIZE;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data = {};
        data.pSysMem = dots.data();
        data.SysMemPitch = SIZE;
        ComPtr<ID3D11Texture2D> tex;
        if (FAILED(dev->CreateTexture2D(&td, &data, tex.GetAddressOf()))) return;
        dev->CreateShaderResourceView(tex.Get(), nullptr, s_noise.ReleaseAndGetAddressOf());

        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        dev->CreateSamplerState(&sd, s_noiseSampler.ReleaseAndGetAddressOf());

        // 焼いた模様は、床を斜めに見てもぼやけないように読む
        sd.Filter = D3D11_FILTER_ANISOTROPIC;
        sd.MaxAnisotropy = 4;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        dev->CreateSamplerState(&sd, s_bakedSampler.ReleaseAndGetAddressOf());
    }

    /// @brief 外の建物（真ん中の x・z、半分の幅 x・z、屋上の高さ）。外周の壁（外側は 21）より外に置く
    struct BuildingDef { float x, z, hx, hz, top; };
    constexpr BuildingDef BUILDINGS[] =
    {
        // 北（+Z）
        { -16.0f, 26.0f, 5.0f, 4.0f,  9.0f }, {  -5.5f, 28.0f, 4.5f, 5.0f, 12.0f }, {  4.0f, 25.5f, 4.0f, 3.5f,  8.0f }, { 14.5f, 27.5f, 5.5f, 5.0f, 10.5f },
        // 南（-Z）
        { -13.0f,-27.0f, 6.0f, 5.0f, 10.0f }, {  -1.5f,-25.5f, 4.5f, 3.5f,  8.0f }, {  6.5f,-28.0f, 2.2f, 2.2f, 16.0f }, { 15.5f,-26.0f, 5.0f, 4.0f,  9.0f },
        // 東（+X）
        {  26.5f,-11.0f, 4.5f, 6.0f,  9.5f }, {  27.5f,  1.0f, 5.5f, 5.0f, 12.5f }, { 25.5f, 12.0f, 3.5f, 5.0f,  8.0f },
        // 西（-X）
        { -26.0f,-13.0f, 4.0f, 5.5f,  8.5f }, { -28.0f, -2.5f, 2.4f, 2.4f, 15.0f }, { -26.5f, 6.0f, 4.5f, 5.0f, 10.5f }, { -25.5f, 16.0f, 3.5f, 4.0f,  8.0f },
    };

    /// @brief 軸に沿った箱（lo〜hi）の、axis の向きの面を1枚足す。sign は外向きの正負
    void AddFace(std::vector<MapVertex>& out, int axis, float sign, const Vector3& lo, const Vector3& hi, Material m, float seed)
    {
        // 面の横と縦の軸。MapLight.hlsli で傾きをワールドへ直すときと同じ決まり
        const int u = (axis == 0) ? 2 : 0;
        const int v = (axis == 1) ? 2 : 1;
        Vector3 n;
        (&n.x)[axis] = sign;

        MapVertex c[4];
        for (int i = 0; i < 4; ++i)
        {
            const float w = (&hi.x)[u] - (&lo.x)[u];
            const float h = (&hi.x)[v] - (&lo.x)[v];
            const float a = (i & 1) ? w : 0.0f;
            const float b = (i & 2) ? h : 0.0f;
            (&c[i].pos.x)[axis] = (sign > 0.0f) ? (&hi.x)[axis] : (&lo.x)[axis];
            (&c[i].pos.x)[u] = (&lo.x)[u] + a;
            (&c[i].pos.x)[v] = (&lo.x)[v] + b;
            c[i].face = { a, b, w, h };
            c[i].normal = n;
            c[i].material = (float)m;
            c[i].seed = seed;
        }
        // 外から見て時計回りが表
        const bool flip = (c[2].pos - c[0].pos).Cross(c[3].pos - c[0].pos).Dot(n) < 0.0f;
        if (flip) out.insert(out.end(), { c[0], c[3], c[2], c[0], c[1], c[3] });
        else      out.insert(out.end(), { c[0], c[2], c[3], c[0], c[3], c[1] });
    }

    /// @brief 箱を足す。底は見えないので作らない
    void AddBox(std::vector<MapVertex>& out, const Vector3& lo, const Vector3& hi, Material m, float seed)
    {
        for (int axis : { 0, 2 })
            for (float sign : { -1.0f, 1.0f }) AddFace(out, axis, sign, lo, hi, m, seed);
        AddFace(out, 1, 1.0f, lo, hi, m, seed);
    }

    /// @brief 遮蔽物の材質を大きさから決める（高さの決まりは GameServer/MapPatterns.h の表）
    Material PickMaterial(const Collision::AABB& b)
    {
        if (b.max.y < 0.0f) return STEP;    // 段：床から乗れる
        if (b.max.y < 1.0f) return METAL;   // 台：段から乗れる
        const float w = b.max.x - b.min.x, d = b.max.z - b.min.z;
        if (fabsf(w - d) < 0.1f) return CRATE;
        // 外周の壁まで伸びている仕切りは、外周と同じ塗り壁にする
        const float reach = (std::max)({ b.max.x, b.max.z, -b.min.x, -b.min.z });
        return (reach > ARENA - 0.1f) ? PLASTER : STONE;
    }

    /// @brief 面を1枚の画像の中に並べ、頂点に画像の中の位置を入れる。背の高い面から順に、左から右へ詰める
    /// @return 焼くときに使う頂点。面のまわりに余白の分を足してある
    std::vector<MapVertex> PackFaces(std::vector<MapVertex>& verts, UINT& width, UINT& height)
    {
        struct Cell { size_t first; float density; UINT w, h, x, y; };
        std::vector<Cell> cells;
        width = height = 0;
        for (size_t i = 0; i < verts.size(); i += 6)
        {
            const MapVertex& v = verts[i];
            const float density = BakeDensity((int)v.material);
            cells.push_back({ i, density, (UINT)ceilf(v.face.z * density) + BAKE_PAD * 2, (UINT)ceilf(v.face.w * density) + BAKE_PAD * 2, 0, 0 });
            width = (std::max)(width, cells.back().w);
        }
        std::sort(cells.begin(), cells.end(), [](const Cell& a, const Cell& b) { return a.h > b.h; });

        UINT x = 0, y = 0, shelf = 0;
        for (Cell& c : cells)
        {
            if (x + c.w > width) { x = 0; y += shelf; shelf = 0; }
            c.x = x;
            c.y = y;
            x += c.w;
            shelf = (std::max)(shelf, c.h);
        }
        height = y + shelf;

        std::vector<MapVertex> out;
        for (const Cell& c : cells)
        {
            const bool back = (verts[c.first + 1].face.x == 0.0f);   // 画像の上では裏返しになる面（AddFace の並べ方で決まる）
            for (size_t i = c.first; i < c.first + 6; ++i)
            {
                MapVertex& v = verts[i];
                v.atlas = { (c.x + BAKE_PAD + v.face.x * c.density) / width, (c.y + BAKE_PAD + v.face.y * c.density) / height };

                // 焼く方は、余白の分だけ外へ広げる
                MapVertex b = v;
                const float gap = BAKE_PAD / c.density;
                const float du = (v.face.x > 0.0f) ? gap : -gap;
                const float dv = (v.face.y > 0.0f) ? gap : -gap;
                (&b.pos.x)[fabsf(v.normal.x) > 0.5f ? 2 : 0] += du;
                (&b.pos.x)[fabsf(v.normal.y) > 0.5f ? 2 : 1] += dv;
                b.face.x += du;
                b.face.y += dv;
                b.atlas.x += du * c.density / width;
                b.atlas.y += dv * c.density / height;
                out.push_back(b);
                if (back && out.size() % 3 == 0) std::swap(out[out.size() - 1], out[out.size() - 2]);
            }
        }
        return out;
    }
}

void MapMesh::Initialize(Graphics& g)
{
    if (!s_layout)
    {
        auto dev = g.GetDevice();
        ComPtr<ID3DBlob> blob;
        if (!ShaderUtil::CreateVS(dev, L"MapVS.hlsl", s_vs.ReleaseAndGetAddressOf(), blob.GetAddressOf())) return;
        CreateNoise(dev);
        const D3D11_INPUT_ELEMENT_DESC layout[] =
        {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT,       0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        };
        dev->CreateInputLayout(layout, 5, blob->GetBufferPointer(), blob->GetBufferSize(), s_layout.GetAddressOf());
    }
    PreparePixelShader(g.GetDevice(), GameSettings::Get().FastGraphics());   // 最初のフレームで止まらないよう、ここで用意しておく
    SetObstacles(g, {});
}

void MapMesh::SetObstacles(Graphics& g, const std::vector<Collision::AABB>& obstacles)
{
    std::vector<MapVertex> verts;
    AddFace(verts, 1, 1.0f, { -ARENA, FLOOR_Y - 1.0f, -ARENA }, { ARENA, FLOOR_Y, ARENA }, FLOOR, 0.0f);

    // 外周の壁。南北は角まで伸ばし、東西は間に収める
    const float out = ARENA + WALL_THICK;
    AddBox(verts, { -out, FLOOR_Y, ARENA }, { out, WALL_TOP, out }, PLASTER, 1.0f);
    AddBox(verts, { -out, FLOOR_Y, -out }, { out, WALL_TOP, -ARENA }, PLASTER, 2.0f);
    AddBox(verts, { ARENA, FLOOR_Y, -ARENA }, { out, WALL_TOP, ARENA }, PLASTER, 3.0f);
    AddBox(verts, { -out, FLOOR_Y, -ARENA }, { -ARENA, WALL_TOP, ARENA }, PLASTER, 4.0f);

    BoxParams params = {};
    for (size_t i = 0; i < obstacles.size() && i < (size_t)MAX_OBSTACLES; ++i)
    {
        const Collision::AABB& b = obstacles[i];
        AddBox(verts, b.min, b.max, PickMaterial(b), 5.0f + (float)i);
        params.rect[i] = { (b.min.x + b.max.x) * 0.5f, (b.min.z + b.max.z) * 0.5f,
                           (b.max.x - b.min.x) * 0.5f, (b.max.z - b.min.z) * 0.5f };
        params.count.x = (float)(i + 1);
    }
    arenaCount = (UINT)verts.size();

    float seed = 30.0f;
    for (const BuildingDef& d : BUILDINGS)
        AddBox(verts, { d.x - d.hx, FLOOR_Y, d.z - d.hz }, { d.x + d.hx, d.top, d.z + d.hz }, BUILDING, seed++);
    totalCount = (UINT)verts.size();
    const std::vector<MapVertex> bakeVerts = PackFaces(verts, bakeWidth, bakeHeight);
    baked.Reset();   // マップが変わったので、次に描くときに焼き直す

    D3D11_BUFFER_DESC bd = {};
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.ByteWidth = (UINT)(sizeof(MapVertex) * verts.size());
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = verts.data();
    g.GetDevice()->CreateBuffer(&bd, &data, vertexBuffer.ReleaseAndGetAddressOf());

    bd.ByteWidth = (UINT)(sizeof(MapVertex) * bakeVerts.size());
    data.pSysMem = bakeVerts.data();
    g.GetDevice()->CreateBuffer(&bd, &data, bakeVertices.ReleaseAndGetAddressOf());

    bd.ByteWidth = sizeof(BoxParams);
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    data.pSysMem = &params;
    g.GetDevice()->CreateBuffer(&bd, &data, boxBuffer.ReleaseAndGetAddressOf());
}

void MapMesh::Draw(Graphics& g, Camera& camera)
{
    if (!s_layout || !vertexBuffer || !boxBuffer) return;
    auto ctx = g.GetContext();

    Graphics::ConstantBuffer cb;
    cb.world = XMMatrixIdentity();   // 頂点は最初からワールドの位置
    cb.view = XMMatrixTranspose(camera.GetViewMatrix());
    cb.projection = XMMatrixTranspose(camera.GetProjectionMatrix(g.GetAspectRatio()));
    ctx->UpdateSubresource(g.GetConstantBuffer(), 0, nullptr, &cb, 0, 0);
    ID3D11Buffer* frame = g.GetConstantBuffer();
    ctx->VSSetConstantBuffers(0, 1, &frame);

    const UINT stride = sizeof(MapVertex), offset = 0;
    ctx->IASetVertexBuffers(0, 1, vertexBuffer.GetAddressOf(), &stride, &offset);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    if (g.IsShadowPass())
    {
        // 影は位置だけで足りるので、共有の深度シェーダーで描く
        ctx->IASetInputLayout(g.GetInputLayout());
        ctx->VSSetShader(g.GetVertexShader(), nullptr, 0);
        ctx->PSSetShader(g.GetPixelShader(), nullptr, 0);
        ctx->Draw(arenaCount, 0);
        return;
    }

    // 設定で描画を変えたら、次のフレームからこちらも切り替わる。焼けなかったら「きれい」で描く
    bool fast = GameSettings::Get().FastGraphics();
    if (fast && PreparePixelShader(g.GetDevice(), true) && !baked)
    {
        Bake(g);
        ctx->IASetVertexBuffers(0, 1, vertexBuffer.GetAddressOf(), &stride, &offset);
    }
    fast = fast && baked;
    if (!fast && !PreparePixelShader(g.GetDevice(), false)) return;

    ctx->IASetInputLayout(s_layout.Get());
    ctx->VSSetShader(s_vs.Get(), nullptr, 0);
    ctx->PSSetShader(fast ? s_fastPS.Get() : s_ps.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, &frame);   // かすませるのに目の位置を使う
    ctx->PSSetConstantBuffers(4, 1, boxBuffer.GetAddressOf());
    ctx->PSSetShaderResources(1, 1, fast ? baked.GetAddressOf() : s_noise.GetAddressOf());
    ctx->PSSetSamplers(1, 1, fast ? s_bakedSampler.GetAddressOf() : s_noiseSampler.GetAddressOf());
    ctx->Draw(totalCount, 0);
}

void MapMesh::Bake(Graphics& g)
{
    if (!bakeVertices || bakeHeight == 0 || bakeHeight > BAKE_MAX) return;
    auto dev = g.GetDevice();
    auto ctx = g.GetContext();

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = bakeWidth;
    td.Height = bakeHeight;
    td.MipLevels = BAKE_MIPS;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> view;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, tex.GetAddressOf()))
        || FAILED(dev->CreateRenderTargetView(tex.Get(), nullptr, target.GetAddressOf()))
        || FAILED(dev->CreateShaderResourceView(tex.Get(), nullptr, view.GetAddressOf()))) return;

    // 今の描く先を覚えておき、焼き終わったら戻す
    ComPtr<ID3D11RenderTargetView> oldTarget;
    ComPtr<ID3D11DepthStencilView> oldDepth;
    ctx->OMGetRenderTargets(1, oldTarget.GetAddressOf(), oldDepth.GetAddressOf());
    D3D11_VIEWPORT oldView = {};
    UINT viewCount = 1;
    ctx->RSGetViewports(&viewCount, &oldView);

    ctx->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)bakeWidth, (float)bakeHeight, 0.0f, 1.0f };
    ctx->RSSetViewports(1, &vp);

    const UINT stride = sizeof(MapVertex), offset = 0;
    ctx->IASetVertexBuffers(0, 1, bakeVertices.GetAddressOf(), &stride, &offset);
    ctx->IASetInputLayout(s_layout.Get());
    ctx->VSSetShader(s_bakeVS.Get(), nullptr, 0);
    ctx->PSSetShader(s_bakePS.Get(), nullptr, 0);
    ctx->PSSetShaderResources(1, 1, s_noise.GetAddressOf());
    ctx->PSSetSamplers(1, 1, s_noiseSampler.GetAddressOf());
    D3D11_BUFFER_DESC bd = {};
    bakeVertices->GetDesc(&bd);
    ctx->Draw(bd.ByteWidth / stride, 0);

    ctx->OMSetRenderTargets(1, oldTarget.GetAddressOf(), oldDepth.Get());
    ctx->RSSetViewports(1, &oldView);
    ctx->GenerateMips(view.Get());
    baked = view;
}