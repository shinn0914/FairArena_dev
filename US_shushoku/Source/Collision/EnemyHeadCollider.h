#pragma once
#include "Collision/Collider.h"

class Enemy;

class EnemyHeadCollider : public Collider
{
private:
    Enemy* owner;

public:
    EnemyHeadCollider(Enemy* enemy)
        : owner(enemy)
    {
    }

    ColliderType GetColliderType() const override
    {
        return ColliderType::RemotePlayerHead;
    }

    Collision::AABB GetAABB() const override;

    Enemy* GetOwner() const
    {
        return owner;
    }
};