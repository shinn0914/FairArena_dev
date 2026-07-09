#include "Weapon.h"
#include <algorithm>
#include"WeaponData.h"
#include"Debug.h"

Weapon::Weapon()
  : Weapon(WeaponData())
{
}

Weapon::Weapon(const WeaponData& weapondata)
    : data(weapondata)
{
    currentAmmo = data.magazinesize;
    reserveAmmo = data.reserveAmmo;    //予備弾薬
}

void Weapon::Update(float deltaTime)
{
    if (timer > 0.0f)
    {
        timer -= deltaTime;
    }
    if (reloading)
    {
        reloadTimer += deltaTime;

        if (reloadTimer >= data.reloadTime)
        {
            int needAmmo =
                data.magazinesize -
                currentAmmo;

            int supply = std::min(needAmmo, reserveAmmo);

            currentAmmo += supply;

            reserveAmmo -= supply;

            reloading = false;

            reloadTimer = 0.0f;

            Debug::Log("Reload Complete : " + std::to_string(currentAmmo) + " / " + std::to_string(reserveAmmo));
        }
    }
}

bool Weapon::canShoot() const
{
    return !reloading && timer <= 0.0f && currentAmmo > 0;
}

void Weapon::Shoot()
{
    if (!canShoot())
    {
        return;
    }

    timer = data.fireRate;
    currentAmmo--;

    //デバッグログ
    Debug::Log("Ammo : " + std::to_string(currentAmmo) + " / " + std::to_string(reserveAmmo));
}

int Weapon::GetCurrentAmmo() const
{
    return currentAmmo;
}

int Weapon::GetReserveAmmo() const
{
    return reserveAmmo;
}


//リロード処理
void Weapon::Reload()
{
    if (reloading)
    {
        return;
    }

    if (currentAmmo == data.magazinesize)
    {
        return;
    }

    if (reserveAmmo <= 0)
    {
        return;
    }

    reloading = true;

    reloadTimer = 0.0f;

    Debug::Log("Reload Start");
}

bool Weapon::IsReloading() const
{
    return reloading;
}

float Weapon::GetBulletSpeed() const
{
    return data.bulletSpeed;
}

int Weapon::GetDamage() const
{
    return data.damage;
}

void Weapon::FullReload()
{
    currentAmmo = data.magazinesize;
    reserveAmmo = data.reserveAmmo;
    reloading = false;
    reloadTimer = 0.0f;
}
