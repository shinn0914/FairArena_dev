#pragma once

#include<DirectXMath.h>
#include<SimpleMath.h>

class Bullet
{
private:
	DirectX::SimpleMath::Vector3 position;
	DirectX::SimpleMath::Vector3 velocity;

	float lifeTime = 3.0f;

	bool dead = false;

public:
	Bullet(
		const DirectX::SimpleMath::Vector3& startPos,
		const DirectX::SimpleMath::Vector3& direction,
		float speed);

	void Update(float dt);

	bool IsDead() const;

	void Destroy();

	DirectX::SimpleMath::Vector3 Getposition() const;
	DirectX::SimpleMath::Vector3 GetVelocity() const;	
};

