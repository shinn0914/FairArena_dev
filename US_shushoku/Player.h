#pragma once
#include "GameObject.h"
#include"Collider.h"
#include<SimpleMath.h>

class Graphics;
class Camera;

class Player : public GameObject,public Collider
{
public:
	void Update(float deltaTime,Camera& camera);
	void Draw(Graphics& graphics);
	Collision::AABB GetAABB() const override;
	ColliderType GetColliderType() const override;

	void ResolveCollisionX(const Collision::AABB& block);
	void ResolveCollisionY(const Collision::AABB& block);
	void ResolveCollisionZ(const Collision::AABB& block);

	/// @brief MTV（最小移動ベクトル）方式で AABB との衝突を解決する。
	/// @param block 衝突したブロックの AABB
	void ResolveCollisionMTV(const Collision::AABB& block);

	void AddPositionX(float x);
	void AddPositionY(float y);
	void AddPositionZ(float z);
	
	//ダメージ処理
	void Damage(int value);
	bool IsDead() const;
	int GetHP() const;

	void SetHP(int value); ///< サーバー権威 HP をセットする

	DirectX::SimpleMath:: Vector3 GetVelocity() const;

	void SetGround(bool ground)
	{
		isGround = ground;
	};
private:
	DirectX::SimpleMath::Vector3 velocity =
	{
		0,
		0,
		0
	};

	int hp = 100;

	float moveSpeed = 12.0f;

	float acceleration = 40.0f;

	float friction = 20.0f;

	float gravity = -30.0f;

	float jumpPower = 10.0f;

	bool isGround = false;

	Collision::AABB aabb;

	
	


	
};

