#include "Collision/EnemyBodyCollider.h"
#include"World/Enemy.h"

Collision::AABB EnemyBodyCollider::GetAABB() const
{
    return owner->GetBodyAABB();
}
