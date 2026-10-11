#pragma once

#include <DirectXMath.h>

#include"Collision/Collision.h"

class Graphics;
class Camera;

class GameObject
{
public:

    virtual ~GameObject() = default;

    // ========================================
    // 更新
    // ========================================

    virtual void Update(float deltaTime);


    // ========================================
    // 描画
    // ========================================

    virtual void Draw(Graphics& graphics, Camera& camera);

    // ========================================
    // Position
    // ========================================

    void SetPosition(
        float x,
        float y,
        float z);

    DirectX::XMFLOAT3 GetPosition() const;


protected:

    DirectX::SimpleMath::Vector3 position =
    {
        0,
        0,
        0
    };
};

