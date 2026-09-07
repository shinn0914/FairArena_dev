/**
 * @file Billboard.cpp
 * @brief Billboard の実装。ビュー行列の逆行列からカメラを向く回転を作る。
 */
#include "Billboard.h"
#include "Graphics.h"
#include "ShaderUtil.h"

using namespace DirectX;

Microsoft::WRL::ComPtr<ID3D11Buffer>            Billboard::s_vb;
Microsoft::WRL::ComPtr<ID3D11VertexShader>      Billboard::s_vs;
Microsoft::WRL::ComPtr<ID3D11PixelShader>       Billboard::s_ps;
Microsoft::WRL::ComPtr<ID3D11InputLayout>       Billboard::s_layout;
Microsoft::WRL::ComPtr<ID3D11BlendState>        Billboard::s_additive;
Microsoft::WRL::ComPtr<ID3D11DepthStencilState> Billboard::s_noWrite;
Microsoft::WRL::ComPtr<ID3D11RasterizerState>   Billboard::s_noCull;
bool Billboard::s_ready = false;

void Billboard::Initialize(Graphics& g)
{
    if (s_ready) return;
    auto dev = g.GetDevice();

    Microsoft::WRL::ComPtr<ID3DBlob> vsBlob;
    if (!ShaderUtil::CreateVS(dev, L"BillboardVS.hlsl", s_vs.GetAddressOf(), vsBlob.GetAddressOf())) return;
    if (!ShaderUtil::CreatePS(dev, L"BillboardPS.hlsl", s_ps.GetAddressOf())) return;

    D3D11_INPUT_ELEMENT_DESC layout[] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    dev->CreateInputLayout(layout, 3, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(),
        s_layout.GetAddressOf());

    // 描くたびに色を差し替えるので DEFAULT + UpdateSubresource（4頂点なので誤差の範囲）
    D3D11_BUFFER_DESC bd = {};
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = sizeof(BVertex) * 4;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    dev->CreateBuffer(&bd, nullptr, s_vb.GetAddressOf());

    // 加算合成：背景に光を足すだけなので、描く順番で見た目が変わらない
    D3D11_BLEND_DESC bl = {};
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bl.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&bl, s_additive.GetAddressOf());

    // 深度は読むが書かない。壁には隠れるが、光同士は互いを遮らない
    D3D11_DEPTH_STENCIL_DESC ds = {};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    dev->CreateDepthStencilState(&ds, s_noWrite.GetAddressOf());

    // 面の裏表で消えないよう両面描画にする
    D3D11_RASTERIZER_DESC rs = {};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    rs.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rs, s_noCull.GetAddressOf());

    s_ready = true;
}

void Billboard::Draw(Graphics& g, Camera& camera, const XMFLOAT3& pos,
    float size, const XMFLOAT4& color, float roll)
{
    if (!s_ready) return;
    if (g.IsShadowPass()) return;   // 光は影を落とさない

    auto ctx = g.GetContext();

    // 一辺 1.0 のクアッド。uv は PS で中心からの距離を出すのに使う
    const BVertex v[4] =
    {
        { -0.5f,  0.5f, 0.0f, 0.0f, 0.0f, color.x, color.y, color.z, color.w },
        {  0.5f,  0.5f, 0.0f, 1.0f, 0.0f, color.x, color.y, color.z, color.w },
        { -0.5f, -0.5f, 0.0f, 0.0f, 1.0f, color.x, color.y, color.z, color.w },
        {  0.5f, -0.5f, 0.0f, 1.0f, 1.0f, color.x, color.y, color.z, color.w },
    };
    ctx->UpdateSubresource(s_vb.Get(), 0, nullptr, v, 0, 0);

    // ビュー行列の逆行列から平行移動を捨てると、カメラを向く回転だけが残る
    XMMATRIX faceCamera = XMMatrixInverse(nullptr, camera.GetViewMatrix());
    faceCamera.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);

    XMMATRIX world =
        XMMatrixScaling(size, size, size) *
        XMMatrixRotationZ(roll) *
        faceCamera *
        XMMatrixTranslation(pos.x, pos.y, pos.z);

    Graphics::ConstantBuffer cb;
    cb.world = XMMatrixTranspose(world);
    cb.view = XMMatrixTranspose(camera.GetViewMatrix());
    cb.projection = XMMatrixTranspose(
        XMMatrixPerspectiveFovLH(XMConvertToRadians(45.0f),
            g.GetAspectRatio(), 0.1f, 100.0f));
    ctx->UpdateSubresource(g.GetConstantBuffer(), 0, nullptr, &cb, 0, 0);
    ID3D11Buffer* cbuf = g.GetConstantBuffer();
    ctx->VSSetConstantBuffers(0, 1, &cbuf);

    UINT stride = sizeof(BVertex), offset = 0;
    ctx->IASetInputLayout(s_layout.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->IASetVertexBuffers(0, 1, s_vb.GetAddressOf(), &stride, &offset);
    ctx->VSSetShader(s_vs.Get(), nullptr, 0);
    ctx->PSSetShader(s_ps.Get(), nullptr, 0);

    ctx->RSSetState(s_noCull.Get());
    ctx->OMSetBlendState(s_additive.Get(), nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(s_noWrite.Get(), 0);

    ctx->Draw(4, 0);

    // 後続の描画に影響しないよう既定状態へ戻す
    ctx->RSSetState(nullptr);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(nullptr, 0);
}
