#pragma once
#include "World/GameObject.h"
#include "Collision/Collider.h"
#include"Net/Packets.h"
#include"Sim/Fixed.h"
#include <d3d11.h>
#include <wrl/client.h>

class Graphics;
class Camera;

/**
 * @class Obstacle
 * @brief マップの遮蔽物（可変サイズの箱）。サーバー配信の座標から生成し、描画・衝突に使う。
 *        単位キューブをスケールして描画し、AABB は半サイズと一致させる（視覚＝当たり）。
 */
class Obstacle : public GameObject, public Collider
{
public:
    /// @brief 中心(cx,cy,cz)と半サイズ(hx,hy,hz)で生成。
    Obstacle(Graphics& graphics,
        float cx, float cy, float cz,
        float hx, float hy, float hz);

    /// @brief サーバー配信の MapObstacle（中心＋半サイズ）から生成。
    Obstacle(Graphics& graphics, const MapObstacle& o);

    void Draw(Graphics& graphics, Camera& camera) override;
    Collision::AABB GetAABB() const override;
    ColliderType GetColliderType() const override;

private:
    void CreateMesh(Graphics& graphics);

    float hx, hy, hz;   ///< 半サイズ（描画スケール）
    Collision::AABB aabb;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;
};