#include "World.h"

#include<algorithm>

#include "Graphics.h"
#include "Block.h"
#include"Enemy.h"
#include"Player.h"
#include"Debug.h"

using namespace DirectX::SimpleMath;

void World::Initialize(
    Graphics& graphics)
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
    // 敵
    // ========================================
    enemies.push_back(
        std::make_unique<Enemy>(
            graphics,
            0.0f,
            0.0f,
            10.0f));

    enemies.push_back(
        std::make_unique<Enemy>(
            graphics,
            5.0f,
            0.0f,
            20.0f));
    // ========================================
   // プレイヤー
   // ========================================    
    player = std::make_unique<Player>();
    player->SetPosition(0.0f, 10.0f, 0.0f);

    remotePlayer = std::make_unique<RemotePlayer>(graphics, 5.0f, 0.0f, 5.0f);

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

    // ========================================
    // Enemy更新
    // ========================================

    Vector3 playerPos =
        player->GetPosition();

    for (auto& enemy : enemies)
    {
        enemy->Update(deltaTime);
        enemy->UpdateAI(deltaTime, playerPos, player.get());
    }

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
            case ColliderType::EnemyHead:
            {
                auto head = static_cast<EnemyHeadCollider*>(collider);
                head->GetOwner()->Damage(100);
                bullet.Destroy();
                Debug::Log("HEADSHOT");
                break;
            }
            case ColliderType::EnemyBody:
            {
                auto body = static_cast<EnemyBodyCollider*>(collider);
                body->GetOwner()->Damage(30);
                bullet.Destroy();
                Debug::Log("BODYSHOT");
                break;
            }
            case ColliderType::Block:
                bullet.Destroy();
                Debug::Log("BLOCK HIT");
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

    //enemy破壊処理
    enemies.erase(
        std::remove_if(enemies.begin(), enemies.end(),
            [](const std::unique_ptr<Enemy>& e) { return e->IsDead(); }),
        enemies.end());
}

void World::Draw(Graphics& graphics,Camera& camera)
{
    for (auto& block : blocks)
    {
        block->Draw(graphics,camera);
    }
    for (auto& enemy : enemies)
    {
        enemy->Draw(graphics, camera);
    }
}

std::vector<Collider*> World::GetColliders()
{
    std::vector<Collider*> colliders;

    for (auto& enemy : enemies)
    {
        colliders.push_back(enemy->GetBodyCollider());
        colliders.push_back(enemy->GetHeadCollider());
    }

    for (auto& block : blocks)
    {
        colliders.push_back(block.get());
    }

    colliders.push_back(remotePlayer->GetBodyCollider());
    colliders.push_back(remotePlayer->GetHeadCollider());

    return colliders;
}

std::vector<class Enemy*> World::GetEnemies()
{
    std::vector<Enemy*> result;
    for (auto& e : enemies)
        result.push_back(e.get());
    return result;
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
