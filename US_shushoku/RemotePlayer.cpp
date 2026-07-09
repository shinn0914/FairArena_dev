#include "RemotePlayer.h"
#include "RemotePlayer.h"
#include "Graphics.h"
#include "DebugRenderer.h"
#include "Camera.h"
#include "Debug.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;

struct RemoteVertex
{
    Vector3 position;
    Vector4 color;
};

RemotePlayer::RemotePlayer(Graphics& graphics, float x, float y, float z)
    : bodyCollider(this), headCollider(this)
{
    SetPosition(x, y, z);

    bodyAabb = Collision::SetAABB({ position.x, position.y + 0.9f, position.z }, 1.0f, 1.8f, 1.0f);
    headAabb = Collision::SetAABB({ position.x, position.y + 2.0f, position.z }, 0.5f, 0.5f, 0.5f);

    CreateMesh(graphics);
}

void RemotePlayer::Update(float deltaTime)
{
    bodyAabb = Collision::SetAABB({ position.x, position.y + 0.9f, position.z }, 1.0f, 1.8f, 1.0f);
    headAabb = Collision::SetAABB({ position.x, position.y + 2.0f, position.z }, 0.5f, 0.5f, 0.5f);
}

void RemotePlayer::SetNetworkState(const Vector3& pos, int hp)
{
    position = pos;
    this->hp = hp;
    bodyAabb = Collision::SetAABB({ position.x, position.y + 0.9f, position.z }, 1.0f, 1.8f, 1.0f);
    headAabb = Collision::SetAABB({ position.x, position.y + 2.0f, position.z }, 0.5f, 0.5f, 0.5f);
}

void RemotePlayer::Draw(Graphics& graphics, Camera& camera)
{
    UINT stride = sizeof(RemoteVertex);
    UINT offset = 0;

    auto context =
        graphics.GetContext();

    // VertexBuffer
    context->IASetVertexBuffers(
        0,
        1,
        vertexBuffer.GetAddressOf(),
        &stride,
        &offset);

    // InputLayout
    context->IASetInputLayout(
        graphics.GetInputLayout());

    // Topology
    context->IASetPrimitiveTopology(
        D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // Shader
    context->VSSetShader(
        graphics.GetVertexShader(),
        nullptr,
        0);

    context->PSSetShader(
        graphics.GetPixelShader(),
        nullptr,
        0);

    float blendFactor[4] = { 0,0,0,0 };

    context->OMSetBlendState(
        graphics.GetBlendState(),
        blendFactor,
        0xffffffff);

    // ConstantBuffer
    Graphics::ConstantBuffer cb;

    cb.world = XMMatrixTranspose(
       XMMatrixScaling(0.5f, 0.9f, 0.5f) *
XMMatrixTranslation(position.x, position.y + 0.9f, position.z));

    cb.view =
        XMMatrixTranspose(
            camera.
            GetViewMatrix());

    cb.projection =
        XMMatrixTranspose(
            XMMatrixPerspectiveFovLH(
                XMConvertToRadians(45.0f),
                graphics.GetAspectRatio(),
                0.1f,
                100.0f));

    context->UpdateSubresource(
        graphics.GetConstantBuffer(),
        0,
        nullptr,
        &cb,
        0,
        0);

    ID3D11Buffer* cbuffer =
        graphics.GetConstantBuffer();

    context->VSSetConstantBuffers(
        0,
        1,
        &cbuffer);

    // ========================================
    // 描画
    // 36頂点
    // ========================================

    context->Draw(36, 0);

    // 頭メッシュ描画（体と同じ頂点バッファを再利用）
    cb.world = XMMatrixTranspose(
        XMMatrixScaling(0.25f, 0.25f, 0.25f) *
        XMMatrixTranslation(position.x, position.y + 2.0f, position.z));

    context->UpdateSubresource(graphics.GetConstantBuffer(), 0, nullptr, &cb, 0, 0);
    context->Draw(36, 0);


    DebugRenderer::DrawAABB(GetBodyAABB());
    DebugRenderer::DrawAABB(GetHeadAABB());
}

Collision::AABB RemotePlayer::GetBodyAABB() const { return bodyAabb; }
Collision::AABB RemotePlayer::GetHeadAABB() const { return headAabb; }

RemotePlayerBodyCollider* RemotePlayer::GetBodyCollider() { return &bodyCollider; }
RemotePlayerHeadCollider* RemotePlayer::GetHeadCollider() { return &headCollider; }
void RemotePlayer::Damage(int value)
{
    hp -= value;
    if (hp <= 0) { hp = 0; dead = true; }
    Debug::Log("RemotePlayer HP : " + std::to_string(hp));
}

bool RemotePlayer::IsDead() const { return dead; }
int RemotePlayer::GetHP() const { return hp; }

void RemotePlayer::CreateMesh(Graphics& graphics)
{
    
    RemoteVertex vertices[] =
    {
        // 前面

        { Vector3(-1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(-1, 1,-1), Vector4(0,1,1,1) },
        { Vector3(1, 1,-1), Vector4(0,1,1,1) },

        { Vector3(-1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(1,1,-1), Vector4(0,1,1,1) },
        { Vector3(1,-1,-1), Vector4(0,1,1,1) },
        // 背面
        { Vector3(-1,-1,1), Vector4(0,1,1,1) },
        { Vector3(1, 1,1), Vector4(0,1,1,1) },
        { Vector3(-1, 1,1), Vector4(0,1,1,1) },

        { Vector3(-1,-1,1), Vector4(0,1,1,1) },
        { Vector3(1,-1,1), Vector4(0,1,1,1) },
        { Vector3(1, 1,1), Vector4(0,1,1,1) },

        // 左
        { Vector3(-1,-1, 1), Vector4(0,1,1,1) },
        { Vector3(-1, 1, 1), Vector4(0,1,1,1) },
        { Vector3(-1, 1,-1), Vector4(0,1,1,1) },

        { Vector3(-1,-1, 1), Vector4(0,1,1,1) },
        { Vector3(-1, 1,-1), Vector4(0,1,1,1) },
        { Vector3(-1,-1,-1), Vector4(0,1,1,1) },

        // 右
        { Vector3(1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(1, 1,-1), Vector4(0,1,1,1) },
        { Vector3(1, 1, 1), Vector4(0,1,1,1) },

        { Vector3(1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(1, 1, 1), Vector4(0,1,1,1) },
        { Vector3(1,-1, 1), Vector4(0,1,1,1) },

        // 上
        { Vector3(-1,1,-1), Vector4(0,1,1,1) },
        { Vector3(-1,1, 1), Vector4(0,1,1,1) },
        { Vector3(1,1, 1), Vector4(0,1,1,1) },

        { Vector3(-1,1,-1), Vector4(0,1,1,1) },
        { Vector3(1,1, 1), Vector4(0,1,1,1) },
        { Vector3(1,1,-1), Vector4(0,1,1,1) },

        // 下
        { Vector3(-1,-1, 1), Vector4(0,1,1,1) },
        { Vector3(-1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(1,-1,-1), Vector4(0,1,1,1) },

        { Vector3(-1,-1, 1), Vector4(0,1,1,1) },
        { Vector3(1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(1,-1, 1), Vector4(0,1,1,1) },

    };

    D3D11_BUFFER_DESC bd = {};

    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = sizeof(vertices);
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;

    D3D11_SUBRESOURCE_DATA data = {};

    data.pSysMem = vertices;

    graphics.GetDevice()->CreateBuffer(
        &bd,
        &data,
        &vertexBuffer);
}