#pragma once
#include "Collision.h"

enum class ColliderType
{
    Block,
    EnemyBody,
    EnemyHead,
    Player
};

class Collider
{
public:


    virtual ColliderType GetColliderType() const = 0;

    virtual ~Collider() = default;

    virtual Collision::AABB GetAABB() const = 0;
};
