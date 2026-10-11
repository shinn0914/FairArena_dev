#include "Collision/EnemyHeadCollider.h"
#include "World/Enemy.h"

Collision::AABB EnemyHeadCollider::GetAABB() const
{
    return owner->GetHeadAABB();
}
