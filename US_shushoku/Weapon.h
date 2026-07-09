#pragma once
#include"WeaponData.h"
class Weapon
{
public:
	Weapon();
	Weapon(const WeaponData& weapondata);

	void Update(float deltaTime);

	bool canShoot()const;

	void Shoot();

	int GetCurrentAmmo() const;

	int GetReserveAmmo() const;

	void Reload();

	bool IsReloading() const;

	float GetBulletSpeed() const;

	int GetDamage() const;

	/// @brief マガジンと予備弾薬を初期値にリセットする。ラウンド開始時に呼ぶ。
	void FullReload();
private:

	WeaponData data;

	float timer = 0.0f;

	int currentAmmo;
	int reserveAmmo;

	bool reloading = false;
	float reloadTimer = 0.0f;

};

