#include "RemotePlayerHeadCollider.h"
#include"RemotePlayer.h"

Collision::AABB RemotePlayerHeadCollider::GetAABB() const
{
    return owner->GetHeadAABB();
}
