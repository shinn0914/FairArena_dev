#pragma once
#include "Collision/Collider.h"

class RemotePlayer;

class RemotePlayerBodyCollider : public Collider
{
private:
    RemotePlayer* owner;

public:
    RemotePlayerBodyCollider(RemotePlayer* player)
        : owner(player) {}

    ColliderType GetColliderType() const override
    {
        return ColliderType::RemotePlayerBody;
    }

    Collision::AABB GetAABB() const override;

    RemotePlayer* GetOwner() const { return owner; }
};
