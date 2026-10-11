#pragma once
#include "Collision/Collider.h"

class Enemy;

class EnemyBodyCollider : public Collider
{
private:
    Enemy* owner;

public:
    EnemyBodyCollider(Enemy* enemy)
        : owner(enemy)
    {
    }

    ColliderType GetColliderType() const override
    {
        return ColliderType::RemotePlayerBody;
    }

    Collision::AABB GetAABB() const override;

    Enemy* GetOwner() const
    {
        return owner;
    }
};