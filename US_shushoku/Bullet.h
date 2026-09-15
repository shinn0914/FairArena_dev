#pragma once

#include<DirectXMath.h>
#include<SimpleMath.h>

class Bullet
{
private:
	DirectX::SimpleMath::Vector3 position;
	DirectX::SimpleMath::Vector3 origin;    ///< ”­ŽË“_B‰gŒõ’e‚Ì”ö‚ð‚±‚±‚æ‚èŽè‘O‚ÖL‚Î‚³‚È‚¢‚½‚ß‚ÉŽ‚Â
	DirectX::SimpleMath::Vector3 velocity;

	float lifeTime = 0.3f;   ///< ’e‘¬250‚È‚ç75ƒ†ƒjƒbƒgBƒ}ƒbƒv‘ÎŠp53.7‚ð•¢‚¦‚é

	bool dead = false;

	bool local = false;   ///< Ž©•ª‚ªŒ‚‚Á‚½’e‚©B‰gŒõ’e‚Ì‘¾‚³‚ð•Ï‚¦‚é‚Ì‚ÉŽg‚¤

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

