#pragma once

#include<DirectXMath.h>
#include<SimpleMath.h>

class Bullet
{
private:
	DirectX::SimpleMath::Vector3 position;
	DirectX::SimpleMath::Vector3 origin;    ///< 発射点。曳光弾の尾をここより手前へ伸ばさないために持つ
	DirectX::SimpleMath::Vector3 velocity;

	float lifeTime = 0.3f;   ///< 弾速250なら75ユニット。マップ対角53.7を覆える

	bool dead = false;

	bool local = false;   ///< 自分が撃った弾か。曳光弾の太さを変えるのに使う

public:
	Bullet(
		const DirectX::SimpleMath::Vector3& startPos,
		const DirectX::SimpleMath::Vector3& direction,
		float speed,
		bool fromLocalPlayer = false);

	void Update(float dt);

	bool IsDead() const;

	void Destroy();

	DirectX::SimpleMath::Vector3 Getposition() const;
	DirectX::SimpleMath::Vector3 GetVelocity() const;
	DirectX::SimpleMath::Vector3 GetOrigin() const;
	bool IsLocal() const;
};

