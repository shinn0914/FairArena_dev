/**
 * @file Billboard.cpp
 * @brief Billboard の実装。ビュー行列の逆行列からカメラを向く回転を作る。
 */
#include "Render/Billboard.h"
#include "Render/Graphics.h"
#include "Render/ShaderUtil.h"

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
    cb.projection = XMMatrixTranspose(camera.GetProjectionMatrix(g.GetAspectRatio()));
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

void Billboard::DrawStretched(Graphics& g, Camera& camera,
    const XMFLOAT3& a, const XMFLOAT3& b, float width, const XMFLOAT4& color)
{
    if (!s_ready) return;
    if (g.IsShadowPass()) return;   // 光は影を落とさない

    XMVECTOR va = XMLoadFloat3(&a);
    XMVECTOR vb = XMLoadFloat3(&b);
    XMVECTOR seg = XMVectorSubtract(vb, va);

    float length = XMVectorGetX(XMVector3Length(seg));
    if (length < 1e-4f) return;     // 発射直後は長さが無い

    XMVECTOR axis = XMVector3Normalize(seg);
    XMVECTOR mid = XMVectorScale(XMVectorAdd(va, vb), 0.5f);

    // 幅の方向は「線の軸」と「カメラへの向き」の両方に直交する。
    // これで板を軸まわりに回してカメラへ向けたことになる
    auto cp = camera.GetPosition();
    XMVECTOR toCam = XMVector3Normalize(
        XMVectorSubtract(XMVectorSet(cp.x, cp.y, cp.z, 0.0f), mid));

    XMVECTOR side = XMVector3Cross(axis, toCam);
    float sideLen = XMVectorGetX(XMVector3Length(side));
    // 線が視線とほぼ平行＝自分の射線。真正面から見た線は幅を持たないので描かない
    if (sideLen < 1e-3f) return;
    side = XMVectorScale(side, 1.0f / sideLen);

    // 一辺 1.0 のクアッド。PS は uv の放射減衰なので、細長く伸ばすと
    // 両端がすっと消える細い楕円になり曳光弾として都合が良い
    const BVertex v[4] =
    {
        { -0.5f,  0.5f, 0.0f, 0.0f, 0.0f, color.x, color.y, color.z, color.w },
        {  0.5f,  0.5f, 0.0f, 1.0f, 0.0f, color.x, color.y, color.z, color.w },
        { -0.5f, -0.5f, 0.0f, 0.0f, 1.0f, color.x, color.y, color.z, color.w },
        {  0.5f, -0.5f, 0.0f, 1.0f, 1.0f, color.x, color.y, color.z, color.w },
    };
    auto ctx = g.GetContext();
    ctx->UpdateSubresource(s_vb.Get(), 0, nullptr, v, 0, 0);

    // ローカルの x を幅、y を長さへ写す基底をそのまま world 行列にする。
    // Draw() の faceCamera とは違い、こちらは軸が世界座標で固定される
    XMMATRIX world;
    world.r[0] = XMVectorScale(side, width);
    world.r[1] = XMVectorScale(axis, length);
    world.r[2] = XMVector3Cross(side, axis);   // 面の法線。板なので大きさは問わない
    world.r[3] = XMVectorSetW(mid, 1.0f);

    Graphics::ConstantBuffer cb;
    cb.world = XMMatrixTranspose(world);
    cb.view = XMMatrixTranspose(camera.GetViewMatrix());
    cb.projection = XMMatrixTranspose(camera.GetProjectionMatrix(g.GetAspectRatio()));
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

    // 後続の描画に影響しないよう既定へ戻す
    ctx->RSSetState(nullptr);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(nullptr, 0);
}
