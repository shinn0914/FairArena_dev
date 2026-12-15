/**
 * @file MapMesh.h
 * @brief マップの見た目（床・外周の壁・遮蔽物・外の建物）を、1つの頂点の並びにまとめて描く。
 */
#pragma once
#include <vector>
#include <d3d11.h>
#include <wrl/client.h>
#include "Collision/Collision.h"

class Graphics;
class Camera;

/**
 * @class MapMesh
 * @brief 箱の大きさから材質（石の壁・木箱・金属の箱など）を決め、模様と陰はシェーダー（MapPattern.hlsli）で付ける。
 *        見える形は当たりの箱とぴったり同じ。当たりの判定には使わない。World が持つ。
 *        何個箱があっても、描く命令は1回（影の分を入れて2回）。
 *        描画が「速い」のときは、模様を最初に1回だけ画像へ焼いておき、描くときは読むだけにする
 */
class MapMesh
{
public:
    /// @brief シェーダーを用意し、遮蔽物の無い会場を作る
    void Initialize(Graphics& g);
    /// @brief 遮蔽物を入れて作り直す。試合の始まりに1回だけ呼ぶ
    void SetObstacles(Graphics& g, const std::vector<Collision::AABB>& obstacles);
    /// @brief 影の深度パスでは、外の建物を除いて描く（建物の影が会場に入らないように）
    void Draw(Graphics& g, Camera& camera);

private:
    /// @brief 今のマップの模様を画像に焼く（描画「速い」）。描く先とビューポートは元に戻す
    void Bake(Graphics& g);

    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> boxBuffer;   ///< 遮蔽物の底面（床と接する所の暗がりに使う）
    Microsoft::WRL::ComPtr<ID3D11Buffer> bakeVertices;   ///< 焼くときの頂点（面のまわりに余白を付けたもの）
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> baked;   ///< 焼いた模様。まだ焼いていなければ空
    UINT bakeWidth = 0, bakeHeight = 0;
    UINT arenaCount = 0;   ///< 会場の中の頂点の数。影を落とすのはここまで
    UINT totalCount = 0;   ///< 外の建物も入れた頂点の数
};
