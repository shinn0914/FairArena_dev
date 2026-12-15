/**
 * @file Sky.cpp
 * @brief Sky の実装。緯度と経度で割った半径1の球を、カメラの位置へ動かして描く。
 */
#include "Render/Sky.h"
#include "Render/Graphics.h"
#include "Render/ShaderUtil.h"
#include <cmath>
#include <cstdint>
#include <vector>

using namespace DirectX;

Microsoft::WRL::ComPtr<ID3D11Buffer>            Sky::s_vb;
Microsoft::WRL::ComPtr<ID3D11Buffer>            Sky::s_ib;
Microsoft::WRL::ComPtr<ID3D11VertexShader>      Sky::s_vs;
Microsoft::WRL::ComPtr<ID3D11PixelShader>       Sky::s_ps;
Microsoft::WRL::ComPtr<ID3D11InputLayout>       Sky::s_layout;
Microsoft::WRL::ComPtr<ID3D11DepthStencilState> Sky::s_noDepth;
Microsoft::WRL::ComPtr<ID3D11RasterizerState>   Sky::s_noCull;
UINT Sky::s_indexCount = 0;
bool Sky::s_ready = false;

namespace
{
    constexpr int   SKY_SLICES = 32;      ///< 経度の分け方（横の一周）
    constexpr int   SKY_STACKS = 16;      ///< 緯度の分け方（真上から真下）
    constexpr float SKY_RADIUS = 50.0f;   ///< 球の半径。カメラの遠い面（100）より内側に収める
}

void Sky::Initialize(Graphics& g)
{
    if (s_ready) return;
    auto dev = g.GetDevice();

    Microsoft::WRL::ComPtr<ID3DBlob> vsBlob;
    if (!ShaderUtil::CreateVS(dev, L"SkyVS.hlsl", s_vs.GetAddressOf(), vsBlob.GetAddressOf())) return;
    if (!ShaderUtil::CreatePS(dev, L"SkyPS.hlsl", s_ps.GetAddressOf())) return;

    D3D11_INPUT_ELEMENT_DESC layout[] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    dev->CreateInputLayout(layout, 1, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(),
        s_layout.GetAddressOf());

    // 半径1の球。真上から真下へ緯度ごとに、経度を一周する（継ぎ目は同じ位置の頂点を2つ置く）
    std::vector<XMFLOAT3> verts;
    for (int i = 0; i <= SKY_STACKS; ++i)
    {
        const float phi = XM_PI * i / SKY_STACKS;   // 0＝真上、π＝真下
        for (int j = 0; j <= SKY_SLICES; ++j)
        {
            const float theta = XM_2PI * j / SKY_SLICES;
            verts.push_back({ sinf(phi) * cosf(theta), cosf(phi), sinf(phi) * sinf(theta) });
        }
    }
    std::vector<uint16_t> idx;
    for (int i = 0; i < SKY_STACKS; ++i)
    {
        for (int j = 0; j < SKY_SLICES; ++j)
        {
            const uint16_t a = (uint16_t)(i * (SKY_SLICES + 1) + j);   // この緯度の頂点
            const uint16_t b = (uint16_t)(a + SKY_SLICES + 1);         // 1つ下の緯度の頂点
            idx.insert(idx.end(), { a, b, (uint16_t)(a + 1), (uint16_t)(a + 1), b, (uint16_t)(b + 1) });
        }
    }
    s_indexCount = (UINT)idx.size();

    D3D11_BUFFER_DESC bd = {};
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.ByteWidth = (UINT)(sizeof(XMFLOAT3) * verts.size());
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = verts.data();
    dev->CreateBuffer(&bd, &data, s_vb.GetAddressOf());

    bd.ByteWidth = (UINT)(sizeof(uint16_t) * idx.size());
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    data.pSysMem = idx.data();
    dev->CreateBuffer(&bd, &data, s_ib.GetAddressOf());

    // まだ何も描かれていない所（深度がいちばん奥のまま）だけに描く。書き込みはしない
    D3D11_DEPTH_STENCIL_DESC ds = {};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    dev->CreateDepthStencilState(&ds, s_noDepth.GetAddressOf());

    // 球の内側から見るので、面の裏表で消えないよう両面描画にする
    D3D11_RASTERIZER_DESC rs = {};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    rs.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rs, s_noCull.GetAddressOf());

    s_ready = true;
}

void Sky::Draw(Graphics& g, Camera& camera)
{
    if (!s_ready || g.IsShadowPass()) return;   // 空は影を落とさない
    auto ctx = g.GetContext();

    // 球はいつもカメラの位置に置く。ビュー行列の逆行列の平行移動が、カメラの位置
    const XMMATRIX view = camera.GetViewMatrix();
    const XMVECTOR eye = XMMatrixInverse(nullptr, view).r[3];
    Graphics::ConstantBuffer cb;
    cb.world = XMMatrixTranspose(XMMatrixScaling(SKY_RADIUS, SKY_RADIUS, SKY_RADIUS) * XMMatrixTranslationFromVector(eye));
    cb.view = XMMatrixTranspose(view);
    cb.projection = XMMatrixTranspose(camera.GetProjectionMatrix(g.GetAspectRatio()));
    ctx->UpdateSubresource(g.GetConstantBuffer(), 0, nullptr, &cb, 0, 0);
    ID3D11Buffer* cbuf = g.GetConstantBuffer();
    ctx->VSSetConstantBuffers(0, 1, &cbuf);

    UINT stride = sizeof(XMFLOAT3), offset = 0;
    ctx->IASetInputLayout(s_layout.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetVertexBuffers(0, 1, s_vb.GetAddressOf(), &stride, &offset);
    ctx->IASetIndexBuffer(s_ib.Get(), DXGI_FORMAT_R16_UINT, 0);
    ctx->VSSetShader(s_vs.Get(), nullptr, 0);
    ctx->PSSetShader(s_ps.Get(), nullptr, 0);
    ctx->RSSetState(s_noCull.Get());
    ctx->OMSetDepthStencilState(s_noDepth.Get(), 0);

    ctx->DrawIndexed(s_indexCount, 0, 0);

    // 後続の描画に影響しないよう既定状態へ戻す
    ctx->RSSetState(nullptr);
    ctx->OMSetDepthStencilState(nullptr, 0);
}