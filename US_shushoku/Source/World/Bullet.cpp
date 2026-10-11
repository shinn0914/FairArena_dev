#include "World/Bullet.h"
#include"App/Debug.h"

using namespace DirectX::SimpleMath;

Bullet::Bullet(const DirectX::SimpleMath::Vector3& startPos, const DirectX::SimpleMath::Vector3& direction, float speed, bool fromLocalPlayer)
{
    position = startPos;
    origin = startPos;

    velocity = direction * speed;

    local = fromLocalPlayer;
}

void Bullet::Update(float dt)
{
    position +=
        velocity * dt;

    lifeTime -= dt;

    if (lifeTime <= 0.0f)
    {
        dead = true;
    }
   // Debug::Log(std::to_string(position.x));

}

bool Bullet::IsDead() const
{
	return dead;
}

void Bullet::Destroy()
{
    dead = true;
}

DirectX::SimpleMath::Vector3 Bullet::Getposition() const
{
    return position;
}

DirectX::SimpleMath::Vector3 Bullet::GetVelocity() const
{
    return velocity;
}

DirectX::SimpleMath::Vector3 Bullet::GetOrigin() const
{
    return origin;
}

bool Bullet::IsLocal() const
{
    return local;
}