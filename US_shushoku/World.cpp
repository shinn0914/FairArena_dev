#include "World.h"

#include<algorithm>

#include "Graphics.h"
#include "Block.h"
#include"Player.h"
#include"Debug.h"

using namespace DirectX::SimpleMath;

void World::Initialize(
    Graphics& graphics,
    NetworkRole role)
{
    // ========================================
    // 地面生成
    // ========================================

    for (int z = -10; z < 10; z++)
    {
        for (int x = -10; x < 10; x++)
        {
            blocks.push_back(
                std::make_unique<Block>(
                    graphics,
                    (float)x * 2.0f,
                    -2.0f,
                    (float)z * 2.0f));
        }
    }

    // ========================================
    // 壁
    // ========================================
    for (int y = 0; y < 3; y++)
    {
        for (int x = -10; x < 10; x++)
        {
            blocks.push_back(
                std::make_unique<Block>(
                    graphics,
                    (float)x * 2.0f,
                    (float)y * 2.0f,
                    20.0f));
        }
    }

    for (int y = 0; y < 3; y++)
    {
        for (int x = -10; x < 10; x++)
        {
            blocks.push_back(
                std::make_unique<Block>(
                    graphics,
                    (float)x * 2.0f,
                    (float)y * 2.0f,
                    -20.0f));
        }
    }

    for (int y = 0; y < 3; y++)
    {
        for (int z = -10; z < 10; z++)
        {
            blocks.push_back(
                std::make_unique<Block>(
                    graphics,
                    20.0f,
                    (float)y * 2.0f,
                    (float)z * 2.0f));
        }
    }

    for (int y = 0; y < 3; y++)
    {
        for (int z = -10; z < 10; z++)
        {
            blocks.push_back(
                std::make_unique<Block>(
                    graphics,
                    -20.0f,
                    (float)y * 2.0f,
                    (float)z * 2.0f));
        }
    }
   

    // ========================================
   // プレイヤー
   // ========================================    
    player = std::make_unique<Player>();
    if (role == NetworkRole::Host)
        player->SetPosition(0.0f, 10.0f, 0.0f);
    else
        player->SetPosition(5.0f, 10.0f, 5.0f);

    if (role == NetworkRole::Host)
    {
        player->SetPosition(0.0f, 10.0f, 0.0f);
        remotePlayer = std::make_unique<RemotePlayer>(graphics, 5.0f, 0.0f, 5.0f);
    }
    else
    {
        player->SetPosition(5.0f, 10.0f, 5.0f);
        remotePlayer = std::make_unique<RemotePlayer>(graphics, 0.0f, 0.0f, 0.0f);
    }

}

void World::Update(float deltaTime,Camera& camera)
{
    //for (auto& object : objects)
    //{
    //    object->Update(deltaTime);
    //}
    
    player->Update(
        deltaTime,
        camera);

    player->SetGround(false);

    // ========================================
    // X軸移動
    // ========================================

    player->AddPositionX(
        player->GetVelocity().x * deltaTime);

    for (auto& block : blocks)
        if (Collision::CheckHit(player->GetAABB(), block->GetAABB()))
            player->ResolveCollisionX(block->GetAABB());
    // ========================================
    // Y軸移動
    // ========================================

    player->AddPositionY(
        player->GetVelocity().y * deltaTime);

    for (auto& block : blocks)
        if (Collision::CheckHit(player->GetAABB(), block->GetAABB()))
            player->ResolveCollisionY(block->GetAABB());
    // ========================================
    // Z軸移動
    // ========================================

    player->AddPositionZ(
        player->GetVelocity().z * deltaTime);

    for (auto& block : blocks)
        if (Collision::CheckHit(player->GetAABB(), block->GetAABB()))
            player->ResolveCollisionZ(block->GetAABB());


    remotePlayer->Update(deltaTime);

    // ========================================
    // Bullet更新
    // ========================================
    for (auto& bullet : bullets)
    {
        bullet.Update(deltaTime);
    }

    auto colliders = GetColliders();
    
    for (auto& bullet : bullets)          // ← ループはここだけ
    {
        if (bullet.IsDead()) continue;

        Vector3 pos = bullet.Getposition();
        Vector3 vel = bullet.GetVelocity();

        Collision::Segment ray;
        ray.start = pos;
        ray.end = pos + vel * deltaTime;

        for (auto collider : colliders)
        {
            if (!Collision::IntersectRayAABB(ray, collider->GetAABB()))
                continue;

            switch (collider->GetColliderType())
            {
            case ColliderType::Block:
                bullet.Destroy();
                Debug::Log("BLOCK HIT");
                break;
            case ColliderType::RemotePlayerBody:
                bullet.Destroy();
                if (onRemotePlayerDamaged) onRemotePlayerDamaged(30,false);
                break;

            case ColliderType::RemotePlayerHead:
                bullet.Destroy();
                if (onRemotePlayerDamaged) onRemotePlayerDamaged(100,true);
                break;
            default:
                break;
            }

            if (bullet.IsDead()) break;
        }
    }


    //bullets破壊処理
    bullets.erase(
        std::remove_if(bullets.begin(), bullets.end(),
            [](const Bullet& b) { return b.IsDead(); }),
        bullets.end());

}

void World::Draw(Graphics& graphics,Camera& camera)
{
    for (auto& block : blocks)
    {
        block->Draw(graphics,camera);
    }
    remotePlayer->Draw(graphics, camera);
}

std::vector<Collider*> World::GetColliders()
{
    std::vector<Collider*> colliders;


    
    colliders.push_back(remotePlayer->GetBodyCollider());
    colliders.push_back(remotePlayer->GetHeadCollider());

    for (auto& block : blocks)
    {
        colliders.push_back(block.get());
    }


    return colliders;
}

Player* World::GetPlayer()
{
    return player.get();
}

DirectX::SimpleMath::Vector3 World::GetPlayerPosition() const
{
    return player->GetPosition();
}

std::vector<Bullet>& World::GetBullets()
{
    return bullets;
}

RemotePlayer* World::GetRemotePlayer()
{
    return remotePlayer.get();
}
