#include "EnemyBodyCollider.h"
#include"Enemy.h"

Collision::AABB EnemyBodyCollider::GetAABB() const
{
    return owner->GetBodyAABB();
}
