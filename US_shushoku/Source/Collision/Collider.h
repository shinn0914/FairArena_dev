#pragma once
#include "Collision/Collision.h"

enum class ColliderType
{
    Block,
    RemotePlayerBody,
    RemotePlayerHead,
    Player
};

class Collider
{
public:


    virtual ColliderType GetColliderType() const = 0;

    virtual ~Collider() = default;

    virtual Collision::AABB GetAABB() const = 0;
};
