/**
 * @file Player.cpp
 * @brief プレイヤーの入力・移動・衝突解決処理。
 *        衝突解決は MTV（最小移動ベクトル）方式を採用し角でのスライドを実現する。
 */
#define NOMINMAX
#include "World/Player.h"
#include "App/Input.h"
#include "Render/Graphics.h"
#include "App/Debug.h"
#include "Render/DebugRenderer.h"
#include "World/Camera.h"
#include <algorithm>

using namespace DirectX::SimpleMath;

/// @brief 落下速度の上限（トンネリング防止）
static constexpr float MAX_FALL_SPEED = -20.0f;

void Player::Update(float deltaTime, Camera& camera)
{
}

void Player::Draw(Graphics& graphics)
{
}

void Player::ResolveCollisionMTV(const Collision::AABB& block)
{
    Collision::AABB self = GetAABB();

    // 各軸のめり込み量を計算
    float overlapX = std::min(self.max.x, block.max.x) - std::max(self.min.x, block.min.x);
    float overlapY = std::min(self.max.y, block.max.y) - std::max(self.min.y, block.min.y);
    float overlapZ = std::min(self.max.z, block.max.z) - std::max(self.min.z, block.min.z);

    // めり込みがない軸はスキップ
    if (overlapX <= 0 || overlapY <= 0 || overlapZ <= 0) return;

    // 最小めり込み軸を選択して押し返す（MTV）
    if (overlapY <= overlapX && overlapY <= overlapZ)
    {
        // Y 軸が最小 → 上下に押し返す
        if (velocity.y < 0)
        {
            position.y += overlapY;
            isGround = true;
        }
        else
        {
            position.y -= overlapY;
        }
        velocity.y = 0;
    }
    else if (overlapX <= overlapZ)
    {
        // X 軸が最小 → 左右に押し返す（速度は殺さずスライド継続）
        if (self.min.x < block.min.x)
            position.x -= overlapX;
        else
            position.x += overlapX;

        velocity.x = 0;
    }
    else
    {
        // Z 軸が最小 → 前後に押し返す（速度は殺さずスライド継続）
        if (self.min.z < block.min.z)
            position.z -= overlapZ;
        else
            position.z += overlapZ;

        velocity.z = 0;
    }

    aabb = Collision::SetAABB(
        DirectX::SimpleMath::Vector3(position.x, position.y + 0.5f, position.z),
        0.5f, 1.0f, 0.5f);
}

void Player::ResolveCollisionX(const Collision::AABB& block)
{
    if (velocity.x > 0)
        position.x = block.min.x - 0.5f;
    else if (velocity.x < 0)
        position.x = block.max.x + 0.5f;

    velocity.x = 0;
    aabb = Collision::SetAABB(
        DirectX::SimpleMath::Vector3(position.x, position.y + 0.5f, position.z),
        0.5f, 1.0f, 0.5f);
}

void Player::ResolveCollisionY(const Collision::AABB& block)
{
    if (velocity.y < 0)
    {
        position.y = block.max.y + 0.51f;
        isGround = true;
    }
    else if (velocity.y > 0)
    {
        position.y = block.min.y - 1.0f;
    }

    velocity.y = 0;
    aabb = Collision::SetAABB(
        DirectX::SimpleMath::Vector3(position.x, position.y + 0.5f, position.z),
        0.5f, 1.0f, 0.5f);
}

void Player::ResolveCollisionZ(const Collision::AABB& block)
{
    if (velocity.z > 0)
        position.z = block.min.z - 0.5f;
    else if (velocity.z < 0)
        position.z = block.max.z + 0.5f;

    velocity.z = 0;
    aabb = Collision::SetAABB(
        DirectX::SimpleMath::Vector3(position.x, position.y + 0.5f, position.z),
        0.5f, 1.0f, 0.5f);
}

void Player::AddPositionX(float x)
{
    position.x += x;
    aabb = Collision::SetAABB(
        DirectX::SimpleMath::Vector3(position.x, position.y + 0.5f, position.z),
        0.5f, 1.0f, 0.5f);
}

void Player::AddPositionY(float y)
{
    position.y += y;
    aabb = Collision::SetAABB(
        DirectX::SimpleMath::Vector3(position.x, position.y + 0.5f, position.z),
        0.5f, 1.0f, 0.5f);
}

void Player::AddPositionZ(float z)
{
    position.z += z;
    aabb = Collision::SetAABB(
        DirectX::SimpleMath::Vector3(position.x, position.y + 0.5f, position.z),
        0.5f, 1.0f, 0.5f);
}

void Player::Damage(int value)
{
    hp -= value;
    if (hp < 0) hp = 0;
    Debug::Log("Player HP : " + std::to_string(hp));
}

bool Player::IsDead() const
{
    return hp <= 0;
}

int Player::GetHP() const
{
    return hp;
}

void Player::SetHP(int value)
{
    hp = value;
}

Vector3 Player::GetVelocity() const
{
    return velocity;
}

/// @brief プレイヤーの AABB を返す。
Collision::AABB Player::GetAABB() const
{
    return aabb;
}

/// @brief コライダー種別を返す。
ColliderType Player::GetColliderType() const
{
    return ColliderType::Player;
}
