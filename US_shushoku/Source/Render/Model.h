#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <vector>
#include <string>
#include <map>
#include <DirectXMath.h>
// assimp 6.0.6 のヘッダーは std::numeric_limits<T>::max() を使う。d3d11.h から来る Windows の max マクロが
// あると書き換えられてコンパイルできないので、assimp を読む間だけ max を外し、読んだら元に戻す
#pragma push_macro("max")
#undef max
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#pragma pop_macro("max")
#include "World/Camera.h"

class Graphics;

/// @brief assimp モデル。スキニング（ボーンアニメ）対応。静的メッシュもそのまま描ける。
class Model
{
public:
    static constexpr int MAX_BONES = 128;   ///< 定数バッファに載せるボーン上限

    bool Load(Graphics& graphics, const std::string& path);
    /// @brief クリップ名で再生開始（例 "Idle_Gun"）。存在しなければ何もしない。
    /// @param loop    終端でループするか
    /// @param restart 同じクリップでも先頭から鳴らし直す（連射の射撃モーション用）
    void Play(const std::string& clipName, bool loop = true, bool restart = false);
    /// @brief アニメ時刻を進めてボーン行列を再計算する。
    void Update(float dt);
    /// @brief 輪郭の光（リムライト）の色の既定値。相手の色分けを入れる前からの水色
    static constexpr DirectX::XMFLOAT3 DEFAULT_RIM = { 0.5f, 0.7f, 1.0f };

    /// @param fovOverrideDeg 0 以外ならその垂直FOVで投影する（ビューモデル用）
    /// @param rimColor 輪郭の光の色。相手は味方と敵で色を変える（step4）
    void Draw(Graphics& graphics, Camera& camera, const DirectX::XMMATRIX& world,
        float fovOverrideDeg = 0.0f, const DirectX::XMFLOAT3& rimColor = DEFAULT_RIM);

    bool IsLoaded()   const { return !meshes.empty(); }
    bool HasSkeleton() const { return boneCount > 0; }
    /// @brief 現在再生中のクリップ名（未再生なら空）。
    const std::string& CurrentClip() const { return currentName; }
    /// @brief ノード（ボーン）のモデル空間行列を取得。銃のアタッチ用。
    bool GetNodeTransform(const std::string& name, DirectX::XMMATRIX& out) const;

    /// @brief 指定ノードが参照するメッシュを描画対象から外す。
    ///        モデルに同梱された武器（Swat の Pistol など）を消すのに使う。
    void HideNodeMeshes(const std::string& nodeName);

private:
    struct Mesh
    {
        Microsoft::WRL::ComPtr<ID3D11Buffer> vb;
        Microsoft::WRL::ComPtr<ID3D11Buffer> ib;
        UINT indexCount = 0;
        std::string name;      ///< assimp のメッシュ名。表示の切り替えに使う
        bool visible = true;   ///< false のメッシュは Draw で飛ばす
    };
    std::vector<Mesh> meshes;

    Assimp::Importer importer;        ///< aiScene の寿命を保持する（解放させない）
    const aiScene* scene = nullptr;

    std::map<std::string, int> boneIndex;  ///< ボーン名 -> ID
    std::vector<aiMatrix4x4>   boneOffset; ///< 逆バインド行列
    std::vector<aiMatrix4x4>   boneFinal;  ///< スキニング用の最終行列
    std::map<std::string, aiMatrix4x4> nodeModel; ///< ノード名 -> モデル空間行列（アタッチ用）
    aiMatrix4x4 globalInverse;
    int boneCount = 0;

    const aiAnimation* current = nullptr;
    std::string currentName;
    float animTime = 0.0f;   ///< tick 単位
    bool  animLoop = true;

    void ReadHierarchy(float t, const aiNode* node, const aiMatrix4x4& parent);

    static void EnsureShaders(Graphics& graphics);
    static Microsoft::WRL::ComPtr<ID3D11VertexShader> s_vs;
    static Microsoft::WRL::ComPtr<ID3D11PixelShader>  s_ps;
    static Microsoft::WRL::ComPtr<ID3D11InputLayout>  s_layout;
    static Microsoft::WRL::ComPtr<ID3D11Buffer>       s_boneCB;
    static Microsoft::WRL::ComPtr<ID3D11Buffer>       s_paramCB;   ///< ModelPS の ModelParams（b3）
    static Microsoft::WRL::ComPtr<ID3D11VertexShader> s_shadowVS;
    static bool s_ready;
};