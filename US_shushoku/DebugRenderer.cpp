#include "DebugRenderer.h"
#include "Graphics.h"

using namespace DirectX;

struct DebugVertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT4 color;
};

void DebugRenderer::DrawLine(
    const DirectX::XMFLOAT3& start,
    const DirectX::XMFLOAT3& end)
{
    if (!enabled) return;
    Line line;

    line.start = start;
    line.end = end;

    lines.push_back(line);
}

void DebugRenderer::DrawAABB(
    const Collision::AABB& aabb)
{
    if (!enabled) return;
    auto min = aabb.min;
    auto max = aabb.max;

    // ëOñ 
    DrawLine({ min.x,min.y,min.z }, { max.x,min.y,min.z });
    DrawLine({ max.x,min.y,min.z }, { max.x,max.y,min.z });
    DrawLine({ max.x,max.y,min.z }, { min.x,max.y,min.z });
    DrawLine({ min.x,max.y,min.z }, { min.x,min.y,min.z });

    // îwñ 
    DrawLine({ min.x,min.y,max.z }, { max.x,min.y,max.z });
    DrawLine({ max.x,min.y,max.z }, { max.x,max.y,max.z });
    DrawLine({ max.x,max.y,max.z }, { min.x,max.y,max.z });
    DrawLine({ min.x,max.y,max.z }, { min.x,min.y,max.z });

    // ê⁄ë±
    DrawLine({ min.x,min.y,min.z }, { min.x,min.y,max.z });
    DrawLine({ max.x,min.y,min.z }, { max.x,min.y,max.z });
    DrawLine({ max.x,max.y,min.z }, { max.x,max.y,max.z });
    DrawLine({ min.x,max.y,min.z }, { min.x,max.y,max.z });
}

void DebugRenderer::Render(Graphics& graphics,Camera& camera)
{
    if (lines.empty())
    {
        return;
    }

    std::vector<DebugVertex> vertices;

    // =========================
    // Line Å® Vertexïœä∑
    // =========================

    for (auto& line : lines)
    {
        vertices.push_back(
            {
                line.start,
                XMFLOAT4(1,0,0,1)
            });

        vertices.push_back(
            {
                line.end,
                XMFLOAT4(1,0,0,1)
            });
    }

    // =========================
    // VertexBufferê∂ê¨
    // =========================

    D3D11_BUFFER_DESC bd = {};

    bd.Usage = D3D11_USAGE_DYNAMIC;

    bd.ByteWidth =
        UINT(sizeof(DebugVertex) *
            vertices.size());

    bd.BindFlags =
        D3D11_BIND_VERTEX_BUFFER;

    bd.CPUAccessFlags =
        D3D11_CPU_ACCESS_WRITE;

    Microsoft::WRL::ComPtr<ID3D11Buffer>
        vertexBuffer;

    D3D11_SUBRESOURCE_DATA data = {};

    data.pSysMem = vertices.data();

    graphics.GetDevice()->CreateBuffer(
        &bd,
        &data,
        &vertexBuffer);

    // =========================
    // ï`âÊê›íË
    // =========================

    UINT stride =
        sizeof(DebugVertex);

    UINT offset = 0;

    auto context =
        graphics.GetContext();

    context->IASetVertexBuffers(
        0,
        1,
        vertexBuffer.GetAddressOf(),
        &stride,
        &offset);

    context->IASetInputLayout(
        graphics.GetInputLayout());

    context->IASetPrimitiveTopology(
        D3D11_PRIMITIVE_TOPOLOGY_LINELIST);

    context->VSSetShader(
        graphics.GetVertexShader(),
        nullptr,
        0);

    context->PSSetShader(
        graphics.GetPixelShader(),
        nullptr,
        0);

    // =========================
    // ConstantBuffer
    // =========================

    Graphics::ConstantBuffer cb;

    cb.world =
        XMMatrixTranspose(
            XMMatrixIdentity());

    cb.view =
        XMMatrixTranspose(
            camera.
            GetViewMatrix());

    cb.projection =
        XMMatrixTranspose(
            XMMatrixPerspectiveFovLH(
                XMConvertToRadians(45.0f),
                1280.0f / 720.0f,
                0.1f,
                1000.0f));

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

    // =========================
    // ï`âÊ
    // =========================

    context->Draw(
        UINT(vertices.size()),
        0);

    // =========================
    // Clear
    // =========================

    lines.clear();
}
