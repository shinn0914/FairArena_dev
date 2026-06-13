#pragma once
#include "GameObject.h"
#include "Collider.h"
#include "RemotePlayerBodyCollider.h"
#include "RemotePlayerHeadCollider.h"
#include <SimpleMath.h>
#include<d3d11.h>
#include<wrl/client.h>

class Graphics;
class Camera;

class RemotePlayer : public GameObject
{
public:
    RemotePlayer(Graphics& graphics, float x, float y, float z);

    void Update(float deltaTime) override;
    void Draw(Graphics& graphics, Camera& camera) override;

    // ネットワーク受信した位置・HP をここに書き込む
    void SetNetworkState(
        const DirectX::SimpleMath::Vector3& pos,
        int hp);

    Collision::AABB GetBodyAABB() const;
    Collision::AABB GetHeadAABB() const;

    RemotePlayerBodyCollider* GetBodyCollider();
    RemotePlayerHeadCollider* GetHeadCollider();

    void Damage(int value);
    bool IsDead() const;
    int GetHP() const;

private:
    void CreateMesh(Graphics& graphics);

    Collision::AABB bodyAabb;
    Collision::AABB headAabb;

    RemotePlayerBodyCollider bodyCollider;
    RemotePlayerHeadCollider headCollider;

    int hp = 100;
    bool dead = false;

    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;
};

