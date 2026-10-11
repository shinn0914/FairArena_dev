#include "Collision/RemotePlayerHeadCollider.h"
#include"World/RemotePlayer.h"

Collision::AABB RemotePlayerHeadCollider::GetAABB() const
{
    return owner->GetHeadAABB();
}
