#include "World/Enemy.h"
#include"Render/Graphics.h"
#include"Render/DebugRenderer.h"
#include"World/Camera.h"
#include"World/Player.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;

struct Vertex
{
	Vector3 position;
	Vector4 color;
};

Enemy::Enemy(
    Graphics& graphics,
    float x,
    float y,
    float z)
    :
    bodyCollider(this),
    headCollider(this)
{
    SetPosition(x, y, z);

    bodyaabb =
        Collision::SetAABB(
            position,
            1.0f,
            2.0f,
            1.0f);

    Vector3 headPos =
    {
        position.x,
        position.y + 1.5f,
        position.z
    };

    headaabb =
        Collision::SetAABB(
            headPos,
            0.5f,
            0.5f,
            0.5f);

    CreateMesh(graphics);
}

void Enemy::Update(float deltaTime)
{

    attackTimer += deltaTime;

    bodyaabb =
        Collision::SetAABB(
            position,
            1.0f,
            2.0f,
            1.0f);

    Vector3 headPos =
    {
        position.x,
        position.y + 1.5f,
        position.z
    };

    headaabb =
        Collision::SetAABB(
            headPos,
            0.5f,
            0.5f,
            0.5f);
}

void Enemy::UpdateAI(float deltaTime, const DirectX::SimpleMath::Vector3& playerPos,Player* player)
{
    Vector3 direction =
        playerPos - position;

    float distance =
        direction.Length();

    // 近すぎたら止まる
    if (distance <= attackRange)
    {
        if (attackTimer >= attackInterval)
        {
            player->Damage(10);

            attackTimer = 0.0f;

            Debug::Log("Player Damage");
        }

        return;
    }

    direction.Normalize();

    position +=
        direction *
        moveSpeed *
        deltaTime;
}

void Enemy::Draw(Graphics& graphics,Camera& camera)
{
    UINT stride = sizeof(Vertex);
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

    cb.world =
        XMMatrixTranspose(
            XMMatrixTranslation(
                position.x,
                position.y,
                position.z));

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

    DebugRenderer::DrawAABB(GetBodyAABB());
    DebugRenderer::DrawAABB(GetHeadAABB());
}

Collision::AABB Enemy::GetBodyAABB() const
{
	return bodyaabb;
}

Collision::AABB Enemy::GetHeadAABB() const
{
    return headaabb;
}

EnemyBodyCollider* Enemy::GetBodyCollider()
{
    return &bodyCollider;
}

EnemyHeadCollider* Enemy::GetHeadCollider()
{
    return &headCollider;
}

void Enemy::Damage(int value)
{
    hp -= value;

    Debug::Log(
        "Enemy HP : " +
        std::to_string(hp));

    if (hp <= 0)
    {
        dead = true;

        Debug::Log("Enemy Dead");
    }
}

bool Enemy::IsDead() const
{
	return dead;
}

void Enemy::CreateMesh(Graphics& graphics)
{
    Vertex vertices[] =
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
