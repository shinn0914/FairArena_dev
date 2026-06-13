#pragma once

#include "GameObject.h"
#include"Collider.h"

#include <d3d11.h>
#include <wrl/client.h>

class Graphics;

class Block :
    public GameObject, 
    public Collider

{
public:

    Block(
        Graphics& graphics,
        float x,
        float y,
        float z);

    void Draw(Graphics& graphics, Camera& camera) override;

    Collision::AABB GetAABB() const override;

    ColliderType GetColliderType() const override;

private:

    void CreateMesh(Graphics& graphics);

    Collision::AABB aabb;

private:

    Microsoft::WRL::ComPtr<ID3D11Buffer>
        vertexBuffer;
};

