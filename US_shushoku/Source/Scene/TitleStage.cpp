#include "Scene/TitleStage.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "Render/Graphics.h"
#include "Render/Sky.h"
#include "Render/Billboard.h"
#include "Render/DebugRenderer.h"
#include "App/AudioManager.h"
#include "App/Debug.h"

using namespace DirectX::SimpleMath;

namespace
{
    const char* DEMO_PATH = "assets/Demo/title.fadm";

    constexpr float FADE_TIME = 0.6f;         ///< 暗くなる・明るくなるのにかける秒数
    constexpr float END_HOLD = 0.8f;          ///< ラウンドの終わり（最後の1人が倒れた）を見せてから、暗くし始めるまで
    constexpr float BULLET_SPEED = 250.0f;    ///< 曳光弾の速さ。GameScene と同じ
    constexpr float MATCH_VOLUME = 0.5f;                     ///< 試合の音をまとめて下げる割合。BGM の奥でうっすら聞こえるくらいにする
    constexpr float GUNSHOT_VOLUME = 0.2f * MATCH_VOLUME;    ///< 銃声
    constexpr float FOOTSTEP_VOLUME = 0.08f * MATCH_VOLUME;  ///< 足音（銃声より小さく）
    constexpr float IMPACT_VOLUME = 0.06f * MATCH_VOLUME;    ///< 着弾音（足音と同じくらい）
    constexpr float STEP_INTERVAL = 0.34f;    ///< 足音の間隔（秒）。GameScene と同じ
    constexpr float EMPTY_SCENE_SEC = 20.0f;  ///< 記録が読めないときの場面の長さ（空の会場をカメラが回る）

    /// @brief Catmull-Rom 曲線。p1 から p2 までを t（0〜1）でたどる。p0 と p3 は、曲がり方を決める前後の点
    Vector3 CatmullRom(const Vector3& p0, const Vector3& p1, const Vector3& p2, const Vector3& p3, float t)
    {
        const float t2 = t * t;
        const float t3 = t2 * t;
        return 0.5f * ((2.0f * p1) + (p2 - p0) * t
            + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2
            + (3.0f * p1 - p0 - 3.0f * p2 + p3) * t3);
    }

    /// @brief なめらかに追うときに、このフレームで差を縮める割合。rate は1秒あたりの速さ
    float Follow(float rate, float dt) { return 1.0f - expf(-rate * dt); }
}

TitleStage::TitleStage(Graphics& g, AudioManager& audioRef)
    : audio(audioRef)
{
    world.Initialize(g, MAX_PLAYERS);   // 自分はいないので、4人とも相手として描く
    Billboard::Initialize(g);
    Sky::Initialize(g);
    effects.Initialize(g);
    flags.Initialize(g);
    LoadDemo(g);
    BeginRound(0);
}

void TitleStage::LoadDemo(Graphics& g)
{
    if (!DemoFile::Load(DEMO_PATH, packets))
        Debug::Log(std::string("[Title] 試合の記録を読めません（空の会場を流します）: ") + DEMO_PATH);

    // マップとモードを読み、ラウンドの切れ目を探す。ラウンドは、始まり（GameStart か RoundStart）から RoundEnd まで
    bool inRound = false;
    Round r;
    for (size_t i = 0; i < packets.size(); ++i)
    {
        const DemoFile::Packet& p = packets[i];
        const PacketType type = (PacketType)p.data[0];
        if (type == PacketType::MapData && p.data.size() >= sizeof(MapDataPacket))
        {
            std::memcpy(&map, p.data.data(), sizeof(map));
            hasMap = true;
        }
        if (type == PacketType::GameStart && p.data.size() >= sizeof(GameStartPacket))
        {
            GameStartPacket gs{};
            std::memcpy(&gs, p.data.data(), sizeof(gs));
            mode = gs.mode;
        }
        if (type == PacketType::GameStart || type == PacketType::RoundStart)
        {
            r.first = i + 1;
            r.startMs = p.timeMs;
            inRound = true;
        }
        if (type == PacketType::RoundEnd && inRound)
        {
            r.last = i;
            r.endMs = p.timeMs;
            rounds.push_back(r);
            inRound = false;
        }
    }
    if (hasMap)
    {
        world.SetObstacles(map, g);
        effects.SetObstacles(map);
    }

    // 記録が無い・ラウンドが1つも無いときは、空の会場をカメラが回るだけの場面にする（止まった画面にはしない）。
    // 人は席に割り当てないので描かれない
    if (rounds.empty())
    {
        packets.clear();
        Round empty;
        empty.endMs = (uint32_t)(EMPTY_SCENE_SEC * 1000.0f);
        rounds.push_back(empty);
        return;
    }
    world.AssignRemotePlayers(-1, mode);   // 自分の席は無し。チーム 0 を青、ほかを赤で描く
}

void TitleStage::Restart()
{
    // 離れている間は相手の補間（届いた時刻で数える）が止まっていたので、ラウンドの頭から流し直す
    BeginRound((roundIndex + 1) % (int)rounds.size());
}

Vector3 TitleStage::SpawnOf(int slot) const
{
    const SpawnPoint sp = hasMap ? map.spawns[slot] : SpawnPoint{ 0, 0, 0 };
    return Vector3((float)sp.x, -1.0f, (float)sp.z);   // BeginRound で立たせる高さと同じ
}

void TitleStage::SkipFadeIn()
{
    darkness = 0.0f;
    UpdateCamera(0.0f);   // 場面の頭と同じ位置と向き（人は出現地点のままなので、BeginRound のときと同じになる）
}

void TitleStage::BeginRound(int index)
{
    roundIndex = index;
    const Round& r = rounds[index];
    next = r.first;
    playMs = (float)r.startMs;
    sceneTime = 0.0f;
    sceneLength = (float)(r.endMs - r.startMs) / 1000.0f + END_HOLD + FADE_TIME;
    endTimer = -1.0f;
    darkness = 1.0f;

    // 全員を出現地点へ（倒れていた人も立ち上がる）。前の場面の弾・薬莢・火花と、撃っていた度合いは持ち越さない
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        heat[s] = 0.0f;
        RemotePlayer* rp = world.GetRemotePlayer(s);
        if (!rp) continue;
        const SpawnPoint sp = hasMap ? map.spawns[s] : SpawnPoint{ 0, 0, 0 };
        rp->SnapTo({ (float)sp.x, -1.0f, (float)sp.z }, 100);
        rp->SetYaw(sp.yaw * (DirectX::XM_2PI / 65536.0f));
    }
    world.GetBullets().clear();
    effects.Clear();

    // カメラのレール。見ている点（撃ち合いの真ん中）の周りを、斜め上から回る。点は見ている点からの位置。
    // 場面ごとに、始まりの角度を黄金角（約137.5度）ずつずらし、回る向きを交互に変える。何周しても同じ眺めが続かない
    const float base = shot * 2.39996f;
    const float dir = (shot % 2 == 0) ? 1.0f : -1.0f;
    for (int k = 0; k < 6; ++k)
    {
        const float angle = base + dir * 0.3f * k;                      // 5区間で約86度
        const float radius = 8.5f + 2.0f * sinf(k * 1.3f + shot);       // 寄ったり離れたり
        const float height = 6.0f + 1.5f * cosf(k * 0.9f + shot * 0.7f);
        rail[k] = Vector3(sinf(angle) * radius, height, cosf(angle) * radius);
    }
    ++shot;
    closeIn = 0.0f;
    UpdateCamera(0.0f);
}

void TitleStage::Update(float dt)
{
    dt = (std::min)(dt, 0.1f);   // ウィンドウのドラッグなどで止まっても、場面を飛ばさない
    sceneTime += dt;
    flags.Update(dt);

    const Round& r = rounds[roundIndex];
    if (endTimer < 0.0f)
    {
        // 記録の上の時刻まで進め、その時刻までに届いていたパケットを渡す
        playMs += dt * 1000.0f;
        while (next <= r.last && next < packets.size() && packets[next].timeMs <= playMs)
            Apply(packets[next++]);
        if (playMs >= (float)r.endMs) endTimer = 0.0f;   // ラウンドの終わりに着いた
    }
    else endTimer += dt;

    // 頭で明るくし、終わりに着いたら少し見せてから暗くする。暗くなりきったら次のラウンドへ（最後の次は最初）
    if (endTimer < END_HOLD) darkness = (std::max)(0.0f, darkness - dt / FADE_TIME);
    else darkness = (std::min)(1.0f, (endTimer - END_HOLD) / FADE_TIME);
    if (endTimer >= END_HOLD + FADE_TIME)
    {
        BeginRound((roundIndex + 1) % (int)rounds.size());
        return;
    }

    world.Update(dt, camera);
    effects.Update(dt);
    UpdateCamera(dt);
    PlayStepsAndImpacts(dt);
}

void TitleStage::PlayStepsAndImpacts(float dt)
{
    // 足音：走っている人の所で、間隔ごとに5種から鳴らす（直前と同じ音は続けない）
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        RemotePlayer* rp = world.GetRemotePlayer(s);
        if (!rp || rp->GetHP() <= 0 || rp->GetSpeed() <= 2.0f)
        {
            stepTimer[s] = 0.0f;   // 止まっている
            continue;
        }
        // 走り出したら、最初の足音は少し待ってから。待つ長さを席ごとに変えて、同時に走り出しても重ならないようにする
        if (stepTimer[s] == 0.0f) stepTimer[s] = STEP_INTERVAL * (0.25f + 0.25f * s);
        stepTimer[s] -= dt;
        if (stepTimer[s] > 0.0f) continue;
        stepTimer[s] = STEP_INTERVAL;
        int i = rand() % 4;
        if (i >= lastStep) ++i;   // 直前の番号を飛ばす
        lastStep = i;
        char name[16];
        sprintf_s(name, "footstep_%02d", i + 1);
        const Vector3 p = rp->GetPosition();
        audio.Play3D(name, { p.x, p.y, p.z }, FOOTSTEP_VOLUME);
    }
    // 着弾音：弾が会場に当たった所で
    for (const Vector3& p : world.GetImpacts())
        audio.Play3D("impact", { p.x, p.y, p.z }, IMPACT_VOLUME);
}

void TitleStage::Apply(const DemoFile::Packet& p)
{
    // 使うのは毎 tick の状態だけ。倒れた人は HP 0 になるので World::Draw が描かなくなる
    const size_t size = p.data.size();
    if ((PacketType)p.data[0] != PacketType::GameState || size < GAME_STATE_HEADER_SIZE) return;
    GameStatePacket gs{};
    std::memcpy(&gs, p.data.data(), (std::min)(size, sizeof(gs)));
    if (gs.playerCount > MAX_PLAYERS || size != GameStateWireSize(gs.playerCount)) return;   // NetworkManager と同じ確かめ方

    for (int s = 0; s < gs.playerCount; ++s)
    {
        RemotePlayer* rp = world.GetRemotePlayer(s);
        if (!rp) continue;
        const PlayerView& v = gs.players[s];
        rp->SetNetworkState({ v.x, v.y, v.z }, v.hp, gs.seq, gs.serverTick, v.yaw, (int16_t)v.pitch);
        if (!v.fired) continue;

        // 撃った：射撃のモーション・曳光弾・小さめの銃声・薬莢と火花。向きの式は GameScene と同じ（WeaponSim.h の AimDir）
        rp->OnFired();
        const Vector3 from = rp->GetPosition() + Vector3(0.0f, 1.5f, 0.0f);
        const float yaw = v.yaw * (DirectX::XM_2PI / 65536.0f);
        const float pitch = v.pitch * (DirectX::XM_2PI / 65536.0f);
        const Vector3 dir(sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch));
        world.GetBullets().emplace_back(from, dir, BULLET_SPEED, false);
        effects.OnShot(rp->GetMuzzlePosition(), from, dir, BULLET_SPEED);
        audio.Play3D("gunshot", { from.x, from.y, from.z }, GUNSHOT_VOLUME);
        heat[s] += 0.35f;
    }
}

void TitleStage::UpdateCamera(float dt)
{
    // 見る点：生きている人たちの真ん中。撃っている人ほど重くして、撃ち合いの方を向く
    Vector3 sum(0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    float hottest = 0.0f;
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        heat[s] -= heat[s] * Follow(1.0f, dt);   // 1秒ほどで冷める
        RemotePlayer* rp = world.GetRemotePlayer(s);
        if (!rp || rp->GetHP() <= 0) continue;
        const float w = 1.0f + 4.0f * heat[s];
        sum += rp->GetPosition() * w;
        weight += w;
        hottest = (std::max)(hottest, heat[s]);
    }
    Vector3 target = (weight > 0.0f) ? sum / weight : Vector3(0.0f, -1.0f, 0.0f);

    // 離れている人まで画面に入るよう、真ん中からいちばん遠い人の距離に合わせて引く（2倍まで）
    float spread = 0.0f;
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        RemotePlayer* rp = world.GetRemotePlayer(s);
        if (!rp || rp->GetHP() <= 0) continue;
        const Vector3 d = rp->GetPosition() - target;
        spread = (std::max)(spread, sqrtf(d.x * d.x + d.z * d.z));
    }
    const float wantBack = std::clamp(0.6f + spread / 8.0f, 1.0f, 2.0f);

    target.y += 1.2f;   // 足元ではなく胸のあたり
    if (dt <= 0.0f)     // 場面の頭はすぐに合わせる
    {
        lookAt = target;
        pullBack = wantBack;
    }
    else
    {
        lookAt += (target - lookAt) * Follow(1.0f, dt);
        pullBack += (wantBack - pullBack) * Follow(0.7f, dt);
    }

    // 撃ち合いが続いている間は、見ている点へ寄る
    closeIn += ((std::min)(1.0f, hottest) - closeIn) * Follow(0.8f, dt);

    // レールの上の位置。場面の長さをかけて、6点の端から端まで（5区間）をたどる
    const float u = (std::min)(1.0f, sceneTime / sceneLength) * 5.0f;
    const int i = (std::min)((int)u, 4);
    const Vector3 offset = CatmullRom(rail[(std::max)(i - 1, 0)], rail[i], rail[i + 1], rail[(std::min)(i + 2, 5)], u - i);

    // 撃ち合いの間は、3割5分まで寄る。会場の壁より内側、障害物より上に収める
    Vector3 pos = lookAt + offset * (pullBack * (1.0f - 0.35f * closeIn));
    pos.x = std::clamp(pos.x, -18.0f, 18.0f);
    pos.z = std::clamp(pos.z, -18.0f, 18.0f);
    pos.y = (std::max)(pos.y, 3.0f);

    const Vector3 d = lookAt - pos;
    camera.SetPosition(pos);
    camera.SetLook(atan2f(d.x, d.z), atan2f(d.y, sqrtf(d.x * d.x + d.z * d.z)));   // 0 が +Z、右回りに +X

    // 聞き手＝カメラ
    const Vector3 f = camera.GetForward();
    audio.SetListener({ pos.x, pos.y, pos.z }, { f.x, f.y, f.z });
}

void TitleStage::Draw(Graphics& g)
{
    // GameScene::Draw と同じ順：影の深度 → 空 → 会場とプレイヤーと弾。旗と薬莢も影を落とす
    if (g.BeginShadowPass())
    {
        world.Draw(g, camera);
        flags.Draw(g, camera);
        effects.DrawCasings(g, camera);
        g.EndShadowPass();
    }
    Sky::Draw(g, camera);
    flags.Draw(g, camera);
    effects.DrawCasings(g, camera);   // 曳光弾（World::Draw の最後に描く）より先に。光の後に描くと、手前の光を消してしまう
    world.Draw(g, camera);

    // 銃口の光。壁の陰では深度で隠れる
    for (int s = 0; s < MAX_PLAYERS; ++s)
    {
        RemotePlayer* rp = world.GetRemotePlayer(s);
        if (!rp || rp->GetHP() <= 0 || rp->GetMuzzleTimer() <= 0.0f) continue;
        const Vector3 m = rp->GetMuzzlePosition();
        Billboard::Draw(g, camera, { m.x, m.y, m.z }, 0.5f, { 1.0f, 0.85f, 0.45f, 1.0f }, rp->GetMuzzleRoll());
    }
    effects.DrawSparks(g, camera);
    DebugRenderer::Render(g, camera);   // 開発用の当たり判定の箱（試合で ON にしたまま戻ったとき）
}