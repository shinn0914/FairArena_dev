/**
 * @file World.cpp
 * @brief World の実装。Phase3 以降、弾の当たり判定はサーバーが担うため
 *        クライアント側の RemotePlayer 衝突処理は持たない。
 */
#include "World/World.h"
#include "Render/Graphics.h"
#include "World/Block.h"
#include "World/Player.h"
#include "App/Debug.h"
#include "App/PerfLog.h"
#include "Sim/Hitbox.h"

using namespace DirectX::SimpleMath;

void World::Initialize(Graphics& graphics, int remoteCount)
{
    bulletFx.Initialize(graphics);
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

    // 弾の見た目も、同じ箱で止める
    std::vector<Collision::AABB> boxes;
    for (auto& o : obstacles) boxes.push_back(o->GetAABB());
    bulletFx.SetBoxes(boxes);
}

void World::Update(float deltaTime, Camera& camera)
{
    // プレイヤー移動は決定論シム(SimStep)が担当。ここでは動かさない。
    // 相手は、試合の席に割り当てた人だけ動かす
    for (int s = 0; s < MAX_PLAYERS; ++s)
        if (RemotePlayer* r = GetRemotePlayer(s)) r->Update(deltaTime);

    bulletFx.Update(deltaTime);
}

void World::Fire(int slot, const Vector3& eye, const Vector3& muzzle, const Vector3& dir, float speed, bool local)
{
    BulletFx::Hit hit = bulletFx.FindWall(eye, dir);

    // 壁より手前に、当たりうる人がいればそこで止める。箱は当たりの判定と同じ（Sim/Hitbox.h）
    for (int s = 0; s < RuleOf(gameMode).players; ++s)
    {
        if (s == slot || TeamOf(gameMode, (uint8_t)s) == TeamOf(gameMode, (uint8_t)slot)) continue;
        RemotePlayer* r = GetRemotePlayer(s);
        const bool self = (s == ownSlot);
        if (self ? player->GetHP() <= 0 : (!r || r->GetHP() <= 0)) continue;
        const Vector3 p = self ? player->GetPosition() : r->GetPosition();
        for (const Hitbox::Box& box : { Hitbox::HeadBox(p.x, p.y, p.z), Hitbox::BodyBox(p.x, p.y, p.z) })
        {
            const float d = Hitbox::RayHitDist(eye.x, eye.y, eye.z, dir.x, dir.y, dir.z, hit.dist, box);
            if (d < 0.0f) continue;
            hit.dist = d;
            hit.axis = -1;
        }
    }

    // 相手の銃口は、最後に描いたときの位置。まだ描いていないと離れた所を指すので、そのときは目から出す
    const bool drawn = (muzzle - eye).LengthSquared() < 4.0f;
    bulletFx.Fire(eye, drawn ? muzzle : eye, dir, hit, speed, local);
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

    bulletFx.Draw(graphics, camera);   // 弾痕と曳光弾。深度を書かないので最後に描く
}

Player* World::GetPlayer()
{
    return player.get();
}

Vector3 World::GetPlayerPosition() const
{
    return player->GetPosition();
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
    ownSlot = mySlot;
    gameMode = mode;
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