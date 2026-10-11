#pragma once

#include "World/GameObject.h"
#include"Collision/Collider.h"
#include"App/Debug.h"
#include"World/Camera.h"
#include"Collision/EnemyBodyCollider.h"
#include"Collision/EnemyHeadCollider.h"

#include<d3d11.h>
#include<wrl/client.h>

class Player;

class Enemy : public GameObject
{
private:

    Collision::AABB bodyaabb;
    Collision::AABB headaabb;

    EnemyBodyCollider bodyCollider;
    EnemyHeadCollider headCollider;

    int hp = 100;

    bool dead = false;

    float moveSpeed = 3.0f;

    //攻撃間隔
    float attackTimer = 0.0f;
    float attackInterval = 1.0f;

    float attackRange = 2.0f;

    Microsoft::WRL::ComPtr<ID3D11Buffer>vertexBuffer;

public:
    Enemy(
        Graphics& graphics,
        float x,
        float y,
        float z);

    void Update(float deltaTime) override;

    void UpdateAI(float deltaTime,const DirectX::SimpleMath::Vector3& playerPos,Player* player);

    void Draw(Graphics& graphics, Camera& camera) override;

    Collision::AABB GetBodyAABB() const ;

    Collision::AABB GetHeadAABB() const;

    EnemyBodyCollider* GetBodyCollider();
    EnemyHeadCollider* GetHeadCollider();

    void Damage(int value);

    bool IsDead() const;


private:
    void CreateMesh(Graphics& graphics);
};

