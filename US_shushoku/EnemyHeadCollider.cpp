#include "EnemyHeadCollider.h"
#include "Enemy.h"

Collision::AABB EnemyHeadCollider::GetAABB() const
{
    return owner->GetHeadAABB();
}
