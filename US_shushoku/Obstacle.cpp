#include "Obstacle.h"
#include "Graphics.h"
#include "DebugRenderer.h"
#include "Camera.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;

namespace {
    struct ObstacleVertex { Vector3 position; Vector4 color; };
    // 遮蔽物の色（見やすいオレンジ。好みで変更可）
    const Vector4 C = { 1.0f, 0.55f, 0.2f, 1.0f };
}

Obstacle::Obstacle(Graphics& graphics,
    float cx, float cy, float cz,
    float halfX, float halfY, float halfZ)
    : hx(halfX), hy(halfY), hz(halfZ)
{
    SetPosition(cx, cy, cz);
    // 半サイズ＝描画スケールと一致 → 視覚と当たりが揃う
    aabb = Collision::SetAABB({ cx, cy, cz }, hx * 2.0f, hy * 2.0f, hz * 2.0f);
    CreateMesh(graphics);
}

void Obstacle::CreateMesh(Graphics& graphics)
{
    // 単位キューブ（-1..1）。Draw でスケールする。
    ObstacleVertex vertices[] =
    {
        // 前面
        { Vector3(-1,-1,-1), C }, { Vector3(-1, 1,-1), C }, { Vector3(1, 1,-1), C },
        { Vector3(-1,-1,-1), C }, { Vector3(1, 1,-1), C }, { Vector3(1,-1,-1), C },
        // 背面
        { Vector3(-1,-1, 1), C }, { Vector3(1, 1, 1), C }, { Vector3(-1, 1, 1), C },
        { Vector3(-1,-1, 1), C }, { Vector3(1,-1, 1), C }, { Vector3(1, 1, 1), C },
        // 左
        { Vector3(-1,-1, 1), C }, { Vector3(-1, 1, 1), C }, { Vector3(-1, 1,-1), C },
        { Vector3(-1,-1, 1), C }, { Vector3(-1, 1,-1), C }, { Vector3(-1,-1,-1), C },
        // 右
        { Vector3(1,-1,-1), C }, { Vector3(1, 1,-1), C }, { Vector3(1, 1, 1), C },
        { Vector3(1,-1,-1), C }, { Vector3(1, 1, 1), C }, { Vector3(1,-1, 1), C },
        // 上（少し明るく）
        { Vector3(-1,1,-1), {1,0.7f,0.35f,1} }, { Vector3(-1,1, 1), {1,0.7f,0.35f,1} }, { Vector3(1,1, 1), {1,0.7f,0.35f,1} },
        { Vector3(-1,1,-1), {1,0.7f,0.35f,1} }, { Vector3(1,1, 1), {1,0.7f,0.35f,1} }, { Vector3(1,1,-1), {1,0.7f,0.35f,1} },
        // 下
        { Vector3(-1,-1, 1), C }, { Vector3(-1,-1,-1), C }, { Vector3(1,-1,-1), C },
        { Vector3(-1,-1, 1), C }, { Vector3(1,-1,-1), C }, { Vector3(1,-1, 1), C },
    };

    D3D11_BUFFER_DESC bd = {};
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = sizeof(vertices);
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;

    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = vertices;

    graphics.GetDevice()->CreateBuffer(&bd, &data, &vertexBuffer);
}

Obstacle::Obstacle(Graphics& graphics, const MapObstacle& o)
    : Obstacle(graphics,
        Fixed::FromRaw(o.cx).ToFloat(), Fixed::FromRaw(o.cy).ToFloat(), Fixed::FromRaw(o.cz).ToFloat(),
        Fixed::FromRaw(o.hx).ToFloat(), Fixed::FromRaw(o.hy).ToFloat(), Fixed::FromRaw(o.hz).ToFloat())
{
}

void Obstacle::Draw(Graphics& graphics, Camera& camera)
{
    UINT stride = sizeof(ObstacleVertex);
    UINT offset = 0;
    auto context = graphics.GetContext();

    context->IASetVertexBuffers(0, 1, vertexBuffer.GetAddressOf(), &stride, &offset);
    context->IASetInputLayout(graphics.GetInputLayout());
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(graphics.GetVertexShader(), nullptr, 0);
    context->PSSetShader(graphics.GetPixelShader(), nullptr, 0);

    Graphics::ConstantBuffer cb;
    // Block と違い、半サイズでスケールしてから移動
    cb.world = XMMatrixTranspose(
        XMMatrixScaling(hx, hy, hz) *
        XMMatrixTranslation(position.x, position.y, position.z));
    cb.view = XMMatrixTranspose(camera.GetViewMatrix());
    cb.projection = XMMatrixTranspose(
        XMMatrixPerspectiveFovLH(XMConvertToRadians(45.0f),
            graphics.GetAspectRatio(), 0.1f, 100.0f));

    context->UpdateSubresource(graphics.GetConstantBuffer(), 0, nullptr, &cb, 0, 0);
    ID3D11Buffer* cbuffer = graphics.GetConstantBuffer();
    context->VSSetConstantBuffers(0, 1, &cbuffer);

    context->Draw(36, 0);
    DebugRenderer::DrawAABB(GetAABB());
}

Collision::AABB Obstacle::GetAABB() const { return aabb; }
ColliderType Obstacle::GetColliderType() const { return ColliderType::Block; }
