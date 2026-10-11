#include "Collision/RemotePlayerBodyCollider.h"
#include"World/RemotePlayer.h"

Collision::AABB RemotePlayerBodyCollider::GetAABB() const
{
	return owner->GetBodyAABB();
}
