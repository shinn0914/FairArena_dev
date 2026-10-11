#include "RemotePlayerBodyCollider.h"
#include"RemotePlayer.h"

Collision::AABB RemotePlayerBodyCollider::GetAABB() const
{
	return owner->GetBodyAABB();
}
