#include "Model.h"
#include "Graphics.h"
#include "Debug.h"
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>

using namespace DirectX;

namespace { struct MVertex { float x, y, z; float r, g, b, a; }; } // 既存 Vertex と同レイアウト

bool Model::Load(Graphics& g, const std::string& path)
{
    Assimp::Importer imp;
    const aiScene* sc = imp.ReadFile(path,
        aiProcess_Triangulate | aiProcess_JoinIdenticalVertices |
        aiProcess_ConvertToLeftHanded);   // DirectX(LH)へ：巻き順/座標/UVを変換
    if (!sc || (sc->mFlags & AI_SCENE_FLAGS_INCOMPLETE) || !sc->mRootNode)
    {
        Debug::Log(std::string("[Model] load failed: ") + imp.GetErrorString());
        return false;
    }

    for (unsigned m = 0; m < sc->mNumMeshes; ++m)
    {
        const aiMesh* mesh = sc->mMeshes[m];

        // メッシュのマテリアル色（glTF baseColorFactor / OBJ diffuse）を取得
        float cr = 0.8f, cg = 0.8f, cb = 0.8f, ca = 1.0f;
        if (mesh->mMaterialIndex < sc->mNumMaterials)
        {
            const aiMaterial* mat = sc->mMaterials[mesh->mMaterialIndex];
            aiColor4D col(0.8f, 0.8f, 0.8f, 1.0f);
            if (mat->Get(AI_MATKEY_BASE_COLOR, col) == AI_SUCCESS ||
                mat->Get(AI_MATKEY_COLOR_DIFFUSE, col) == AI_SUCCESS)
            {
                cr = col.r; cg = col.g; cb = col.b; ca = col.a;
            }
        }

        std::vector<MVertex> verts(mesh->mNumVertices);
        for (unsigned i = 0; i < mesh->mNumVertices; ++i)
        {
            const aiVector3D& p = mesh->mVertices[i];
            verts[i] = { p.x, p.y, p.z, cr, cg, cb, ca };
        }

        std::vector<uint32_t> indices;
        indices.reserve(mesh->mNumFaces * 3);
        for (unsigned f = 0; f < mesh->mNumFaces; ++f)
            for (unsigned k = 0; k < mesh->mFaces[f].mNumIndices; ++k)
                indices.push_back(mesh->mFaces[f].mIndices[k]);

        Mesh out;
        out.indexCount = (UINT)indices.size();

        D3D11_BUFFER_DESC vbd = {};
        vbd.Usage = D3D11_USAGE_DEFAULT;
        vbd.ByteWidth = (UINT)(verts.size() * sizeof(MVertex));
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA vdata = {}; vdata.pSysMem = verts.data();
        g.GetDevice()->CreateBuffer(&vbd, &vdata, out.vb.GetAddressOf());

        D3D11_BUFFER_DESC ibd = {};
        ibd.Usage = D3D11_USAGE_DEFAULT;
        ibd.ByteWidth = (UINT)(indices.size() * sizeof(uint32_t));
        ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA idata = {}; idata.pSysMem = indices.data();
        g.GetDevice()->CreateBuffer(&ibd, &idata, out.ib.GetAddressOf());

        meshes.push_back(std::move(out));
    }

    Debug::Log("[Model] loaded meshes=" + std::to_string(meshes.size()));
    return true;
}

void Model::Draw(Graphics& g, Camera& camera, const XMMATRIX& world)
{
    auto ctx = g.GetContext();
    UINT stride = sizeof(MVertex), offset = 0;

    ctx->IASetInputLayout(g.GetInputLayout());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g.GetVertexShader(), nullptr, 0);
    ctx->PSSetShader(g.GetPixelShader(), nullptr, 0);

    Graphics::ConstantBuffer cb;
    cb.world = XMMatrixTranspose(world);
    cb.view = XMMatrixTranspose(camera.GetViewMatrix());
    cb.projection = XMMatrixTranspose(
        XMMatrixPerspectiveFovLH(XMConvertToRadians(45.0f),
            g.GetAspectRatio(), 0.1f, 100.0f));
    ctx->UpdateSubresource(g.GetConstantBuffer(), 0, nullptr, &cb, 0, 0);
    ID3D11Buffer* cbuf = g.GetConstantBuffer();
    ctx->VSSetConstantBuffers(0, 1, &cbuf);

    for (auto& mesh : meshes)
    {
        ctx->IASetVertexBuffers(0, 1, mesh.vb.GetAddressOf(), &stride, &offset);
        ctx->IASetIndexBuffer(mesh.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        ctx->DrawIndexed(mesh.indexCount, 0, 0);
    }
}