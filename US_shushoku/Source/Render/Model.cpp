#include "Render/Model.h"
#include "Render/Graphics.h"
#include "App/Debug.h"
#include "Render/ShaderUtil.h"
#include <assimp/postprocess.h>
#include <cmath>

using namespace DirectX;

/// @brief 頂点：位置＋法線＋メッシュ単色＋ボーン4影響
namespace {
    struct MVertex
    {
        float x, y, z;
        float nx, ny, nz;
        float r, g, b, a;
        uint32_t bi[4];
        float    bw[4];
    };
    /// @brief 定数バッファ b1：ボーン行列配列
    struct BoneCB { XMMATRIX bones[Model::MAX_BONES]; };

    /// @brief assimp(列ベクトル規約) -> エンジン(行ベクトル規約) へ転置して変換
    XMMATRIX ToXM(const aiMatrix4x4& m)
    {
        return XMMatrixSet(m.a1, m.b1, m.c1, m.d1,
            m.a2, m.b2, m.c2, m.d2,
            m.a3, m.b3, m.c3, m.d3,
            m.a4, m.b4, m.c4, m.d4);
    }

    const aiNodeAnim* FindChannel(const aiAnimation* anim, const char* name)
    {
        for (unsigned i = 0; i < anim->mNumChannels; ++i)
            if (std::strcmp(anim->mChannels[i]->mNodeName.C_Str(), name) == 0)
                return anim->mChannels[i];
        return nullptr;
    }

    template <class KeyT>
    unsigned FindKey(float t, unsigned num, const KeyT* keys)
    {
        for (unsigned i = 0; i + 1 < num; ++i)
            if (t < (float)keys[i + 1].mTime) return i;
        return (num > 0) ? num - 1 : 0;
    }

    aiVector3D InterpVec(float t, unsigned num, const aiVectorKey* keys)
    {
        if (num == 1) return keys[0].mValue;
        unsigned i = FindKey(t, num, keys);
        unsigned n = (i + 1 < num) ? i + 1 : i;
        float t0 = (float)keys[i].mTime, t1 = (float)keys[n].mTime;
        float f = (t1 > t0) ? (t - t0) / (t1 - t0) : 0.0f;
        if (f < 0) f = 0; else if (f > 1) f = 1;
        return keys[i].mValue + (keys[n].mValue - keys[i].mValue) * f;
    }

    aiQuaternion InterpQuat(float t, unsigned num, const aiQuatKey* keys)
    {
        if (num == 1) return keys[0].mValue;
        unsigned i = FindKey(t, num, keys);
        unsigned n = (i + 1 < num) ? i + 1 : i;
        float t0 = (float)keys[i].mTime, t1 = (float)keys[n].mTime;
        float f = (t1 > t0) ? (t - t0) / (t1 - t0) : 0.0f;
        if (f < 0) f = 0; else if (f > 1) f = 1;
        aiQuaternion out;
        aiQuaternion::Interpolate(out, keys[i].mValue, keys[n].mValue, f);
        out.Normalize();
        return out;
    }
}

Microsoft::WRL::ComPtr<ID3D11VertexShader> Model::s_vs;
Microsoft::WRL::ComPtr<ID3D11PixelShader>  Model::s_ps;
Microsoft::WRL::ComPtr<ID3D11InputLayout>  Model::s_layout;
Microsoft::WRL::ComPtr<ID3D11Buffer>       Model::s_boneCB;
Microsoft::WRL::ComPtr<ID3D11Buffer>       Model::s_paramCB;
Microsoft::WRL::ComPtr<ID3D11VertexShader> Model::s_shadowVS;
bool Model::s_ready = false;


void Model::EnsureShaders(Graphics& g)
{
    if (s_ready) return;
    auto dev = g.GetDevice();

    Microsoft::WRL::ComPtr<ID3DBlob> vsBlob;
    if (!ShaderUtil::CreateVS(dev, L"ModelVS.hlsl", s_vs.GetAddressOf(), vsBlob.GetAddressOf())) return;
    if (!ShaderUtil::CreatePS(dev, L"ModelPS.hlsl", s_ps.GetAddressOf())) return;
    ShaderUtil::CreateVS(dev, L"ModelShadowVS.hlsl", s_shadowVS.GetAddressOf());

    D3D11_INPUT_ELEMENT_DESC layout[] =
    {
        { "POSITION",     0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL",       0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR",        0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_UINT,  0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "BLENDWEIGHT",  0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    dev->CreateInputLayout(layout, 5, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(),
        s_layout.GetAddressOf());

    D3D11_BUFFER_DESC bd = {};
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = sizeof(BoneCB);
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    dev->CreateBuffer(&bd, nullptr, s_boneCB.GetAddressOf());

    // 輪郭の光の色（ModelPS の ModelParams）。定数バッファは 16 バイト単位
    bd.ByteWidth = sizeof(DirectX::XMFLOAT4);
    dev->CreateBuffer(&bd, nullptr, s_paramCB.GetAddressOf());

    s_ready = true;
}

bool Model::Load(Graphics& g, const std::string& path)
{
    EnsureShaders(g);

    scene = importer.ReadFile(path,
        aiProcess_Triangulate | aiProcess_JoinIdenticalVertices |
        aiProcess_GenSmoothNormals | aiProcess_LimitBoneWeights |
        aiProcess_ConvertToLeftHanded);
    if (!scene || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) || !scene->mRootNode)
    {
        Debug::Log(std::string("[Model] load failed: ") + importer.GetErrorString());
        scene = nullptr;
        return false;
    }

    globalInverse = scene->mRootNode->mTransformation;
    globalInverse.Inverse();

    for (unsigned m = 0; m < scene->mNumMeshes; ++m)
    {
        const aiMesh* mesh = scene->mMeshes[m];

        float cr = 0.8f, cg = 0.8f, cb = 0.8f, ca = 1.0f;
        if (mesh->mMaterialIndex < scene->mNumMaterials)
        {
            const aiMaterial* mat = scene->mMaterials[mesh->mMaterialIndex];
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
            aiVector3D n = mesh->HasNormals() ? mesh->mNormals[i] : aiVector3D(0, 1, 0);
            verts[i] = { p.x, p.y, p.z, n.x, n.y, n.z, cr, cg, cb, ca,
                         {0,0,0,0}, {0,0,0,0} };
        }

        // ボーンウェイトを頂点へ（1頂点あたり最大4：LimitBoneWeights 済み）
        for (unsigned b = 0; b < mesh->mNumBones; ++b)
        {
            const aiBone* bone = mesh->mBones[b];
            std::string name = bone->mName.C_Str();
            int id;
            auto it = boneIndex.find(name);
            if (it == boneIndex.end())
            {
                id = boneCount++;
                if (id >= MAX_BONES) { Debug::Log("[Model] bone overflow"); id = MAX_BONES - 1; boneCount = MAX_BONES; }
                boneIndex[name] = id;
                boneOffset.resize(boneCount);
                boneOffset[id] = bone->mOffsetMatrix;
            }
            else id = it->second;

            for (unsigned w = 0; w < bone->mNumWeights; ++w)
            {
                unsigned vid = bone->mWeights[w].mVertexId;
                float    wt = bone->mWeights[w].mWeight;
                if (vid >= verts.size()) continue;
                for (int s = 0; s < 4; ++s)
                    if (verts[vid].bw[s] == 0.0f)
                    {
                        verts[vid].bi[s] = (uint32_t)id; verts[vid].bw[s] = wt; break;
                    }
            }
        }

        std::vector<uint32_t> indices;
        indices.reserve(mesh->mNumFaces * 3);
        for (unsigned f = 0; f < mesh->mNumFaces; ++f)
            for (unsigned k = 0; k < mesh->mFaces[f].mNumIndices; ++k)
                indices.push_back(mesh->mFaces[f].mIndices[k]);

        Mesh out;
        out.indexCount = (UINT)indices.size();
        out.name = mesh->mName.C_Str();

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

    boneFinal.assign(boneCount > 0 ? boneCount : 1, aiMatrix4x4());
    // バインドポーズを1回計算しておく（アニメ未再生でも正しく立つ）
    ReadHierarchy(0.0f, scene->mRootNode, aiMatrix4x4());

    Debug::Log("[Model] meshes=" + std::to_string(meshes.size()) +
        " bones=" + std::to_string(boneCount) +
        " anims=" + std::to_string(scene->mNumAnimations));
    return true;
}

void Model::Play(const std::string& clipName, bool loop, bool restart)
{
    if (!scene) return;
    // 同じクリップの再指定は無視する。ただし restart なら頭から鳴らし直す
    if (currentName == clipName && !restart) return;
    for (unsigned i = 0; i < scene->mNumAnimations; ++i)
    {
        if (clipName == scene->mAnimations[i]->mName.C_Str())
        {
            current = scene->mAnimations[i];
            currentName = clipName;
            animTime = 0.0f;
            animLoop = loop;
            return;
        }
    }
    Debug::Log("[Model] clip not found: " + clipName);
}

void Model::Update(float dt)
{
    if (!scene) return;
    if (current)
    {
        float tps = (float)(current->mTicksPerSecond != 0.0 ? current->mTicksPerSecond : 25.0);
        float dur = (float)current->mDuration;
        animTime += dt * tps;
        if (dur > 0.0f)
        {
            if (animLoop) animTime = fmodf(animTime, dur);
            else if (animTime > dur) animTime = dur;
        }
    }
    ReadHierarchy(animTime, scene->mRootNode, aiMatrix4x4());
}

void Model::ReadHierarchy(float t, const aiNode* node, const aiMatrix4x4& parent)
{
    std::string name = node->mName.C_Str();
    aiMatrix4x4 local = node->mTransformation;

    if (current)
    {
        if (const aiNodeAnim* ch = FindChannel(current, node->mName.C_Str()))
        {
            aiVector3D   s = InterpVec(t, ch->mNumScalingKeys, ch->mScalingKeys);
            aiQuaternion r = InterpQuat(t, ch->mNumRotationKeys, ch->mRotationKeys);
            aiVector3D   p = InterpVec(t, ch->mNumPositionKeys, ch->mPositionKeys);

            aiMatrix4x4 mS, mT;
            aiMatrix4x4::Scaling(s, mS);
            aiMatrix4x4 mR(r.GetMatrix());
            aiMatrix4x4::Translation(p, mT);
            local = mT * mR * mS;
        }
    }

    aiMatrix4x4 global = parent * local;
    nodeModel[name] = globalInverse * global;   // アタッチ用（モデル空間）

    auto it = boneIndex.find(name);
    if (it != boneIndex.end())
        boneFinal[it->second] = globalInverse * global * boneOffset[it->second];

    for (unsigned i = 0; i < node->mNumChildren; ++i)
        ReadHierarchy(t, node->mChildren[i], global);
}

bool Model::GetNodeTransform(const std::string& name, XMMATRIX& out) const
{
    auto it = nodeModel.find(name);
    if (it == nodeModel.end()) return false;
    out = ToXM(it->second);
    return true;
}

void Model::Draw(Graphics& g, Camera& camera, const DirectX::XMMATRIX& world, float fovOverrideDeg,
    const DirectX::XMFLOAT3& rimColor)
{
    if (!s_ready) return;
    auto ctx = g.GetContext();
    UINT stride = sizeof(MVertex), offset = 0;

    ctx->IASetInputLayout(s_layout.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // 深度パス中はライト視点のスキニングシェーダに切り替える（PSは不要）
    if (g.IsShadowPass())
    {
        ctx->VSSetShader(s_shadowVS.Get(), nullptr, 0);
        ctx->PSSetShader(nullptr, nullptr, 0);
    }
    else
    {
        ctx->VSSetShader(s_vs.Get(), nullptr, 0);
        ctx->PSSetShader(s_ps.Get(), nullptr, 0);
    }

    Graphics::ConstantBuffer cb;
    cb.world = XMMatrixTranspose(world);
    cb.view = XMMatrixTranspose(camera.GetViewMatrix());
    cb.projection = XMMatrixTranspose(
        (fovOverrideDeg > 0.0f)
        ? camera.GetProjectionMatrixFov(g.GetAspectRatio(), fovOverrideDeg)
        : camera.GetProjectionMatrix(g.GetAspectRatio()));
    ctx->UpdateSubresource(g.GetConstantBuffer(), 0, nullptr, &cb, 0, 0);
    ID3D11Buffer* cbuf = g.GetConstantBuffer();
    ctx->VSSetConstantBuffers(0, 1, &cbuf);

    // ボーン行列（静的メッシュは単位行列のまま＝重み0なのでシェーダ側で無視される）
    BoneCB bcb;
    for (int i = 0; i < MAX_BONES; ++i) bcb.bones[i] = XMMatrixIdentity();
    for (int i = 0; i < boneCount && i < MAX_BONES; ++i)
        bcb.bones[i] = XMMatrixTranspose(ToXM(boneFinal[i]));
    ctx->UpdateSubresource(s_boneCB.Get(), 0, nullptr, &bcb, 0, 0);
    ID3D11Buffer* bbuf = s_boneCB.Get();
    ctx->VSSetConstantBuffers(1, 1, &bbuf);

    // 輪郭の光の色（step4）。深度パスでは色を描かないので要らない
    if (!g.IsShadowPass())
    {
        const DirectX::XMFLOAT4 param = { rimColor.x, rimColor.y, rimColor.z, 1.0f };
        ctx->UpdateSubresource(s_paramCB.Get(), 0, nullptr, &param, 0, 0);
        ID3D11Buffer* pbuf = s_paramCB.Get();
        ctx->PSSetConstantBuffers(3, 1, &pbuf);
    }

    for (auto& mesh : meshes)
    {
        if (!mesh.visible) continue;   // 非表示にしたメッシュは飛ばす
        ctx->IASetVertexBuffers(0, 1, mesh.vb.GetAddressOf(), &stride, &offset);
        ctx->IASetIndexBuffer(mesh.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        ctx->DrawIndexed(mesh.indexCount, 0, 0);
    }
}

void Model::HideNodeMeshes(const std::string& nodeName)
{
    if (!scene) return;

    // glTF のメッシュ名は Blender のオブジェクト名（Cube.204 など）で意味を持たないので、
    // ノード名から引く。meshes[i] は Load が scene->mMeshes を順に積んだものなので添字が一致する。
    const aiNode* node = scene->mRootNode->FindNode(nodeName.c_str());
    if (!node)
    {
        Debug::Log("[Model] node not found: " + nodeName);
        return;
    }
    for (unsigned i = 0; i < node->mNumMeshes; ++i)
        if (node->mMeshes[i] < meshes.size())
            meshes[node->mMeshes[i]].visible = false;
}