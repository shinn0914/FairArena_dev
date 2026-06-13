#include "Block.h"
#include "Graphics.h"
#include"DebugRenderer.h"
#include"Camera.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;

struct Vertex
{
    Vector3 position;
    Vector4 color;
};

Block::Block(
    Graphics& graphics,
    float x,
    float y,
    float z)
{
    SetPosition(x, y, z);

    // ========================================
    // AABB設定
    // ========================================

    aabb = Collision::SetAABB(
        Vector3(position.x, position.y, position.z),
        2.0f,
        2.0f,
        2.0f);

    CreateMesh(graphics);
}

void Block::CreateMesh(Graphics& graphics)
{
    // ========================================
    // 立方体メッシュ
    // ========================================

    Vertex vertices[] =
    {
        // 前面
        { Vector3(-1,-1,-1), Vector4(1,1,1,1) },
        { Vector3(-1, 1,-1), Vector4(1,1,1,1) },
        { Vector3(1, 1,-1), Vector4(1,1,1,1) },

        { Vector3(-1,-1,-1), Vector4(1,1,1,1) },
        { Vector3(1, 1,-1), Vector4(1,1,1,1) },
        { Vector3(1,-1,-1), Vector4(1,1,1,1) },

        // 背面
        { Vector3(-1,-1,1), Vector4(1,1,1,1) },
        { Vector3(1, 1,1), Vector4(1,1,1,1) },
        { Vector3(-1, 1,1), Vector4(1,1,1,1) },

        { Vector3(-1,-1,1), Vector4(1,1,1,1) },
        { Vector3(1,-1,1), Vector4(1,1,1,1) },
        { Vector3(1, 1,1), Vector4(1,1,1,1) },

        // 左
        { Vector3(-1,-1, 1), Vector4(1,1,1,1) },
        { Vector3(-1, 1, 1), Vector4(1,1,1,1) },
        { Vector3(-1, 1,-1), Vector4(1,1,1,1) },

        { Vector3(-1,-1, 1), Vector4(1,1,1,1) },
        { Vector3(-1, 1,-1), Vector4(1,1,1,1) },
        { Vector3(-1,-1,-1), Vector4(1,1,1,1) },

        // 右
        { Vector3(1,-1,-1), Vector4(1,1,1,1) },
        { Vector3(1, 1,-1), Vector4(1,1,1,1) },
        { Vector3(1, 1, 1), Vector4(1,1,1,1) },

        { Vector3(1,-1,-1), Vector4(1,1,1,1) },
        { Vector3(1, 1, 1), Vector4(1,1,1,1) },
        { Vector3(1,-1, 1), Vector4(1,1,1,1) },

        // 上
        { Vector3(-1,1,-1), Vector4(1,0,1,1) },
        { Vector3(-1,1, 1), Vector4(1,0,1,1) },
        { Vector3(1,1, 1), Vector4(1,0,1,1) },

        { Vector3(-1,1,-1), Vector4(1,0,1,1) },
        { Vector3(1,1, 1), Vector4(1,0,1,1) },
        { Vector3(1,1,-1), Vector4(1,0,1,1) },

        // 下
        { Vector3(-1,-1, 1), Vector4(1,1,1,1) },
        { Vector3(-1,-1,-1), Vector4(1,1,1,1) },
        { Vector3(1,-1,-1), Vector4(1,1,1,1) },

        { Vector3(-1,-1, 1), Vector4(1,1,1,1) },
        { Vector3(1,-1,-1), Vector4(1,1,1,1) },
        { Vector3(1,-1, 1), Vector4(1,1,1,1) },
    };

    D3D11_BUFFER_DESC bd = {};

    bd.Usage =
        D3D11_USAGE_DEFAULT;

    bd.ByteWidth =
        sizeof(vertices);

    bd.BindFlags =
        D3D11_BIND_VERTEX_BUFFER;

    D3D11_SUBRESOURCE_DATA data = {};

    data.pSysMem = vertices;

    graphics.GetDevice()->CreateBuffer(
        &bd,
        &data,
        &vertexBuffer);
}

void Block::Draw(Graphics& graphics,Camera& camera)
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
    DebugRenderer::DrawAABB(GetAABB());
}

Collision::AABB Block::GetAABB() const
{
    return aabb;
}

ColliderType Block::GetColliderType() const
{
    return ColliderType::Block;
}
