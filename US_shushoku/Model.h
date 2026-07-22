#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <vector>
#include <string>
#include <DirectXMath.h>
#include "Camera.h"

class Graphics;

/// @brief assimp で読み込んだ静的メッシュ。マテリアル色を頂点へ焼き、既存シェーダで描く。
class Model
{
public:
    /// @brief glTF/OBJ 等を読み込む。成功で true。
    bool Load(Graphics& graphics, const std::string& path);
    /// @brief world 変換で描画（view/proj は camera から生成）。
    void Draw(Graphics& graphics, Camera& camera, const DirectX::XMMATRIX& world);
    bool IsLoaded() const { return !meshes.empty(); }

private:
    struct Mesh
    {
        Microsoft::WRL::ComPtr<ID3D11Buffer> vb;
        Microsoft::WRL::ComPtr<ID3D11Buffer> ib;
        UINT indexCount = 0;
    };
    std::vector<Mesh> meshes;
};