#pragma once
#include"Collision/Collider.h"

class RemotePlayer;

class RemotePlayerHeadCollider : public Collider
{
private:
    RemotePlayer* owner;

public:
    RemotePlayerHeadCollider(RemotePlayer* player)
        : owner(player) {}

    ColliderType GetColliderType() const override
    {
        return ColliderType::RemotePlayerHead;
    }

    Collision::AABB GetAABB() const override;

    RemotePlayer* GetOwner() const { return owner; }
};

