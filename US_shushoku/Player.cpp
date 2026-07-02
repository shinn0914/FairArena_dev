#include "Player.h"
#include"Input.h"
#include"Graphics.h"
#include"Debug.h"
#include"DebugRenderer.h"
#include"Camera.h"

using namespace DirectX::SimpleMath;

void Player::Update(float deltaTime,Camera& camera)
{
    // =========================
    // 入力
    // =========================
    Vector3 moveDir = Vector3::Zero;

    Vector3 forward = camera.GetForward();
    forward.y = 0;
    forward.Normalize();

    Vector3 right = camera.GetRight();
    right.y = 0;
    right.Normalize();

    if (Input::KeyDown('W')) moveDir += forward;
    if (Input::KeyDown('S')) moveDir -= forward;
    if (Input::KeyDown('A')) moveDir -= right;
    if (Input::KeyDown('D')) moveDir += right;

    if (moveDir.LengthSquared() > 0)
        moveDir.Normalize();

    // =========================
    // 加速
    // =========================
    velocity.x += moveDir.x * acceleration * deltaTime;
    velocity.z += moveDir.z * acceleration * deltaTime;

    // =========================
    // 摩擦
    // =========================
    if (moveDir.LengthSquared() == 0)
    {
        velocity.x -= velocity.x * friction * deltaTime;
        velocity.z -= velocity.z * friction * deltaTime;
    }

    // =========================
    // 速度制限
    // =========================
    Vector2 h = { velocity.x, velocity.z };

    if (h.Length() > moveSpeed)
    {
        h.Normalize();
        h *= moveSpeed;

        velocity.x = h.x;
        velocity.z = h.y;
    }

    // =========================
    // 重力（超重要：空中のみ）
    // =========================
    if (!isGround)
    {
        velocity.y += gravity * deltaTime;
    }

    // =========================
    // ジャンプ
    // =========================
    if (isGround && Input::KeyDown(VK_SPACE))
    {
        velocity.y = jumpPower;
        isGround = false;
    }

} 

void Player::Draw(Graphics& graphics)
{
    DebugRenderer::DrawAABB(GetAABB());
}

Collision::AABB Player::GetAABB() const
{
    return aabb;
}

ColliderType Player::GetColliderType() const
{
    return ColliderType::Player;
}

/*void Player::ResolveCollision(const Collision::AABB& block)
{
    if (velocity.y <= 0)
    {
        position.y =
            block.max.y + 1.0f;

        velocity.y = 0;

        isGround = true;
    }
}*/

void Player::ResolveCollisionX(const Collision::AABB& block)
{
    if (velocity.x > 0)
        position.x = block.min.x - 0.5f;
    else if (velocity.x < 0)
        position.x = block.max.x + 0.5f;

    velocity.x = 0;

    aabb = Collision::SetAABB(position, 0.5f, 1.0f, 0.5f);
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

    aabb = Collision::SetAABB(position, 0.5f, 1.0f, 0.5f);
}

void Player::ResolveCollisionZ(const Collision::AABB& block)
{
    if (velocity.z > 0)
        position.z = block.min.z - 0.5f;
    else if (velocity.z < 0)
        position.z = block.max.z + 0.5f;

    velocity.z = 0;

    aabb = Collision::SetAABB(position, 0.5f, 1.0f, 0.5f);
}

void Player::AddPositionX(float x)
{
    position.x += x;
    aabb = Collision::SetAABB(position, 0.5f, 1.0f, 0.5f);
}

void Player::AddPositionY(float y)
{
    position.y += y;
    aabb = Collision::SetAABB(position, 0.5f, 1.0f, 0.5f);
}

void Player::AddPositionZ(float z)
{
    position.z += z;
    aabb = Collision::SetAABB(position, 0.5f, 1.0f, 0.5f);
}

void Player::Damage(int value)
{
    hp -= value;

    if (hp < 0)
    {
        hp = 0;
    }
    Debug::Log("Player HP : " +std::to_string(hp));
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
