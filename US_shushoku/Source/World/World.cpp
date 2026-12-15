/**
 * @file World.cpp
 * @brief World の実装。Phase3 以降、弾の当たり判定はサーバーが担うため
 *        クライアント側の RemotePlayer 衝突処理は持たない。
 */
#include "World/World.h"
#include <algorithm>
#include "Render/Graphics.h"
#include "World/Block.h"
#include "World/Player.h"
#include "App/Debug.h"
#include "App/PerfLog.h"
#include "Render/Billboard.h"

using namespace DirectX::SimpleMath;

namespace
{
    /// 曳光弾の見た目。長さは1tickの移動量(250/60 = 4.17)より長くして線が途切れないようにする
    constexpr float TRACER_LENGTH = 8.0f;
    constexpr float TRACER_WIDTH = 0.08f;        ///< 相手の弾。横から見るので細くて良い
    constexpr float TRACER_WIDTH_LOCAL = 0.18f;  ///< 自分の弾。ほぼ真正面から見るので太くしないと潰れる
    const DirectX::XMFLOAT4 TRACER_COLOR{ 1.0f, 0.85f, 0.4f, 0.9f };
}

void World::Initialize(Graphics& graphics, int remoteCount)
{
    const double perfStart = PerfLog::NowMs();   // 読み込みの時間を測る（床と壁・相手の模型）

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

    const double perfBlocks = PerfLog::NowMs();

    // プレイヤー・RemotePlayer（GameStart 受信後に SetPlayerSpawn で上書き）
    player = std::make_unique<Player>();
    for (int i = 0; i < remoteCount && i < MAX_PLAYERS; ++i)
        remotePlayers[i] = std::make_unique<RemotePlayer>(graphics, 0.0f, 0.0f, 0.0f);
    player->SetPosition(0.0f, 10.0f, 0.0f);

    PerfLog::Took("World 床と壁", perfBlocks - perfStart);
    PerfLog::Took("World 相手の模型", PerfLog::NowMs() - perfBlocks);
}

void World::SetPlayerSpawn(float x, float z)
{
    player->SetPosition(x, -1.0f, z);   // 床は y = -1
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
    // 相手は、試合の席に割り当てた人だけ動かす
    for (int s = 0; s < MAX_PLAYERS; ++s)
        if (RemotePlayer* r = GetRemotePlayer(s)) r->Update(deltaTime);

    // 死んだ弾の破棄は「次フレームの頭」で行う。当たったフレームのうちに消すと
    // その弾は一度も Draw に渡らず、壁際の曳光弾が丸ごと出なくなる
    bullets.erase(
        std::remove_if(bullets.begin(), bullets.end(),
            [](const Bullet& b) { return b.IsDead(); }),
        bullets.end());

    // 着弾位置は毎フレーム作り直す
    impacts.clear();

    // ブロック・障害物に当たった弾は破棄し、着弾音を鳴らす位置を残す
    for (auto& bullet : bullets)
    {
        // 「今フレームで実際に通った線分」で判定する。移動後の位置からさらに
        // 1フレーム先を見ていると、弾速250では壁の4〜8ユニット手前で破棄されてしまう
        Vector3 prev = bullet.Getposition();
        bullet.Update(deltaTime);
        Vector3 now = bullet.Getposition();

        if (bullet.IsDead()) continue;   // 寿命切れ。次フレームの頭で消える

        Collision::Segment ray{ prev, now };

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
            // IntersectRayAABB は交点を返さないので線分の終端で代用する。
            // 壁を最大 4.17 units(=250/60) 越えるが、曳光弾は深度テストで壁に
            // 隠されるため、見た目には壁で止まって見える。音の定位もこの距離なら実用上問題ない
            impacts.push_back(now);
        }
    }
}

void World::Draw(Graphics& graphics, Camera& camera)
{
    for (auto& block : blocks)
        block->Draw(graphics, camera);

    for (auto& o : obstacles) o->Draw(graphics, camera);

    // 相手。倒れている人（HP 0）は描かない。2対2・4人戦では、ラウンドの途中で倒れた人が
    // 残る（step4）。倒れた位置に立ったまま見えると、生きていると取り違えるため。
    // 観戦している人も描かない（step4b）
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        RemotePlayer* r = GetRemotePlayer(s);
        if (r && r->GetHP() > 0 && s != hiddenSlot) r->Draw(graphics, camera);
    }

    // 曳光弾。弾の現在位置から後方へ線を伸ばすが、発射点より手前へは伸ばさない。
    // 打ち切らないと発射直後に尾がカメラの後ろへ突き抜けて視界を塞ぐ
    for (auto& bullet : bullets)
    {
        Vector3 head = bullet.Getposition();
        Vector3 vel = bullet.GetVelocity();

        float speed = vel.Length();
        if (speed < 1e-4f) continue;
        Vector3 dir = vel / speed;

        Vector3 origin = bullet.GetOrigin();
        Vector3 tail = origin;
        if ((head - origin).Length() > TRACER_LENGTH)
            tail = head - dir * TRACER_LENGTH;

        // 自分の弾は視線とほぼ平行で画面上の太さが潰れるので、太さを変えて補う
        float width = bullet.IsLocal() ? TRACER_WIDTH_LOCAL : TRACER_WIDTH;

        Billboard::DrawStretched(graphics, camera,
            { tail.x, tail.y, tail.z }, { head.x, head.y, head.z },
            width, TRACER_COLOR);
    }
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

RemotePlayer* World::GetRemotePlayer(int slot)
{
    if (slot < 0 || slot >= MAX_PLAYERS || remoteOfSlot[slot] < 0) return nullptr;
    return remotePlayers[remoteOfSlot[slot]].get();
}

RemotePlayer* World::AnyRemotePlayer()
{
    for (int s = 0; s < MAX_PLAYERS; ++s)
        if (RemotePlayer* r = GetRemotePlayer(s)) return r;
    return nullptr;
}

void World::AssignRemotePlayers(int mySlot, GameMode mode)
{
    // 自分以外の席に、順に相手を1人ずつ割り当てる。チームが同じなら味方。
    // 自分がいない（mySlot が -1。タイトルで試合を流す）ときは、チーム 0 を味方の色にする
    const uint8_t myTeam = (mySlot >= 0) ? TeamOf(mode, (uint8_t)mySlot) : 0;
    int next = 0;
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        remoteOfSlot[s] = -1;
        if (s == mySlot || s >= RuleOf(mode).players || next >= MAX_PLAYERS || !remotePlayers[next]) continue;
        remoteOfSlot[s] = next;
        remotePlayers[next]->SetAlly(TeamOf(mode, (uint8_t)s) == myTeam);
        ++next;
    }
}