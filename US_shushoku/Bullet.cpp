#include "Bullet.h"
#include"Debug.h"

using namespace DirectX::SimpleMath;

Bullet::Bullet(const DirectX::SimpleMath::Vector3& startPos, const DirectX::SimpleMath::Vector3& direction, float speed)
{
	position = startPos;

	velocity = direction * speed;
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
