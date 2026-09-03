/**
 * @file World.cpp
 * @brief World の実装。Phase3 以降、弾の当たり判定はサーバーが担うため
 *        クライアント側の RemotePlayer 衝突処理は持たない。
 */
#include "World.h"
#include <algorithm>
#include "Graphics.h"
#include "Block.h"
#include "Player.h"
#include "Debug.h"

using namespace DirectX::SimpleMath;

void World::Initialize(Graphics& graphics)
{
    // 地面
    for (int z = -10; z < 10; z++)
        for (int x = -10; x < 10; x++)
            blocks.push_back(std::make_unique<Block>(
                graphics, (float)x * 2.0f, -2.0f, (float)z * 2.0f));

    // 壁（北・南・東・西）
    for (int y = 0; y < 3; y++)
        for (int x = -10; x < 10; x++)
            blocks.push_back(std::make_unique<Block>(
                graphics, (float)x * 2.0f, (float)y * 2.0f, 20.0f));

    for (int y = 0; y < 3; y++)
        for (int x = -10; x < 10; x++)
            blocks.push_back(std::make_unique<Block>(
                graphics, (float)x * 2.0f, (float)y * 2.0f, -20.0f));

    for (int y = 0; y < 3; y++)
        for (int z = -10; z < 10; z++)
            blocks.push_back(std::make_unique<Block>(
                graphics, 20.0f, (float)y * 2.0f, (float)z * 2.0f));

    for (int y = 0; y < 3; y++)
        for (int z = -10; z < 10; z++)
            blocks.push_back(std::make_unique<Block>(
                graphics, -20.0f, (float)y * 2.0f, (float)z * 2.0f));

    // プレイヤー・RemotePlayer（GameStart 受信後に SetPlayerSpawn で上書き）
    player = std::make_unique<Player>();
    remotePlayer = std::make_unique<RemotePlayer>(graphics, 0.0f, 0.0f, 0.0f);
    player->SetPosition(0.0f, 10.0f, 0.0f);
}

void World::SetPlayerSpawn(int playerID)
{
    if (playerID == 0)
        player->SetPosition(0.0f, -1.0f, -15.0f);
    else
        player->SetPosition(0.0f, -1.0f, 15.0f);
}

void World::SetObstacles(const MapDataPacket& p, Graphics& g)
{
    obstacles.clear();
    for (int i = 0; i < p.count; ++i)
        obstacles.push_back(std::make_unique<Obstacle>(g, p.obstacles[i]));
}

void World::Update(float deltaTime, Camera& camera)
{
    // プレイヤー移動は決定論シム(SimStep)が担当。ここでは動かさない。
    remotePlayer->Update(deltaTime);

    // 弾の移動（視覚フィードバック用）
    for (auto& bullet : bullets)
        bullet.Update(deltaTime);

    // 着弾位置は毎フレーム作り直す
    impacts.clear();

    // ブロック・障害物に当たった弾は破棄し、着弾音を鳴らす位置を残す
    for (auto& bullet : bullets)
    {
        if (bullet.IsDead()) continue;

        Vector3 pos = bullet.Getposition();
        Vector3 vel = bullet.GetVelocity();
        Collision::Segment ray{ pos, pos + vel * deltaTime };

        bool hit = false;
        for (auto& block : blocks)
        {
            if (Collision::IntersectRayAABB(ray, block->GetAABB())) { hit = true; break; }
        }
        if (!hit)
        {
            for (auto& o : obstacles)
            {
                if (Collision::IntersectRayAABB(ray, o->GetAABB())) { hit = true; break; }
            }
        }

        if (hit)
        {
            bullet.Destroy();
            // IntersectRayAABB は交点を返さないので、この 1 フレーム分の始点で代用する。
            // 弾速 100 units/s なら誤差は最大 1.7 units 程度で、音の定位には十分。
            impacts.push_back(pos);
        }
    }

    bullets.erase(
        std::remove_if(bullets.begin(), bullets.end(),
            [](const Bullet& b) { return b.IsDead(); }),
        bullets.end());
}

void World::Draw(Graphics& graphics, Camera& camera)
{
    for (auto& block : blocks)
        block->Draw(graphics, camera);

    for (auto& o : obstacles) o->Draw(graphics, camera);

    remotePlayer->Draw(graphics, camera);
}

Player* World::GetPlayer()
{
    return player.get();
}

Vector3 World::GetPlayerPosition() const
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
