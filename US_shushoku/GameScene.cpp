/**
 * @file GameScene.cpp
 * @brief GameScene の実装。Phase3 専用サーバー構成対応版。
 */
#include "GameScene.h"
#include "Graphics.h"
#include "Input.h"
#include "DebugRenderer.h"
#include "Weapon.h"
#include "SceneType.h"
#include "Collision.h"
#include"Debug.h"
#include "imgui.h"
#include<cmath>

using namespace DirectX::SimpleMath;

GameScene::GameScene(Graphics& graphics, NetworkManager& net)
    : weapon(WeaponData()), network(net)
{
    world.Initialize(graphics);
    SetNetworkCallbacks();
}

void GameScene::SetNetworkCallbacks()
{
    // ゲーム開始通知: playerID を受け取りスポーン位置を設定する
    network.onGameStart = [this](uint8_t id)
        {
            playerID = id;
            world.SetPlayerSpawn(playerID);
            simState = SimState{};
            simState.pos.x = FX_ZERO;
            simState.pos.y = Fixed::FromInt(-1);
            simState.pos.z = Fixed::FromInt(playerID == 0 ? -15 : 15);
            gameStartTime = static_cast<uint32_t>(GetTickCount64());
        };

    // 毎フレームの GameState: RemotePlayer 位置・HP を更新する
    network.onGameState = [this](const GameStatePacket& p)
        {
            gameStarted = true;
            
            auto* remote = world.GetRemotePlayer();
            if (!remote) return;

            if (playerID == 0)
            {
                remote->SetNetworkState({ p.p1x, p.p1y, p.p1z }, p.p1hp,p.seq);
                world.GetPlayer()->SetHP(p.p0hp);
            }
            else
            {
                remote->SetNetworkState({ p.p0x, p.p0y, p.p0z }, p.p0hp,p.seq);
                world.GetPlayer()->SetHP(p.p1hp);
            }
            atdDelta = p.atdDeltaMs;
            atdInteracting = (p.atdInteracting != 0);
            atdFasterID = p.atdFasterID;
            // 自分の位置補正（指数平滑化）
            // 自分の位置補正（大きなデsyncのみスナップ）
            /*auto serverPos = (playerID == 0)
                ? DirectX::SimpleMath::Vector3(p.p0x, p.p0y, p.p0z)
                : DirectX::SimpleMath::Vector3(p.p1x, p.p1y, p.p1z);

            auto clientPos = world.GetPlayerPosition();
            float diff = DirectX::SimpleMath::Vector3::Distance(serverPos, clientPos);

            // 3.0f 以上のずれのみスナップ（壁抜けや瞬間移動の防止）
            if (diff > 3.0f)
            {
                world.GetPlayer()->SetPosition(serverPos.x, serverPos.y, serverPos.z);
            }*/
            // --- reconciliation: compare our prediction at authTick with the server ---
            if (p.authTick != 0 && p.authTick > lastAuthTick && p.authTick <= simTick)
            {
                lastAuthTick = p.authTick;

                SimState auth{};
                auth.pos = { Fixed::FromRaw(p.auth.px), Fixed::FromRaw(p.auth.py), Fixed::FromRaw(p.auth.pz) };
                auth.vel = { Fixed::FromRaw(p.auth.vx), Fixed::FromRaw(p.auth.vy), Fixed::FromRaw(p.auth.vz) };
                auth.onGround = (p.auth.onGround != 0);

                bool tooOld = (simTick - p.authTick) >= (uint32_t)(HIST - 1);
                const SimState& mine = histState[p.authTick & (HIST - 1)];
                bool match = !tooOld
                    && mine.pos == auth.pos
                    && mine.vel == auth.vel
                    && mine.onGround == auth.onGround;

                if (!match)
                {
                    // Rewind to the authoritative state, then replay unacked inputs.
                    reconcileCount++;
                    simState = auth;
                    histState[p.authTick & (HIST - 1)] = auth;
                    for (uint32_t t = p.authTick + 1; t <= simTick; ++t)
                    {
                        SimStep(simState, histInput[t & (HIST - 1)], simWorld);
                        histState[t & (HIST - 1)] = simState;
                    }
                }
            }
        };

    // 命中結果: 被弾が自分ならHP反映（GameState でも更新されるが即時反映用）
    network.onHitResult = [this](const HitResultPacket& p)
        {
            if (p.targetID == playerID)
                world.GetPlayer()->SetHP(p.remainingHP);
        };

    // 勝敗確定: winnerID と自分の playerID を比較して結果を決定する
    network.onGameEnd = [this](uint8_t winnerID)
        {
            resulttype = (winnerID == playerID) ? ResultType::Clear : ResultType::Gameover;
            finished = true;
        };

    // ラウンド終了: スコアを更新し自スポーン位置をリセット
    network.onRoundEnd = [this](uint8_t winnerID, uint8_t p0, uint8_t p1)
        {
            inInterval = true; // インターバル凍結開始
            p0Rounds = p0;
            p1Rounds = p1;
            world.SetPlayerSpawn(playerID);
            simState = SimState{};
            simState.pos.x = FX_ZERO;
            simState.pos.y = Fixed::FromInt(-1);
            simState.pos.z = Fixed::FromInt(playerID == 0 ? -15 : 15);
            weapon.FullReload();

            // 相手のリスポーン位置を即時反映
            int remoteID = 1 - playerID;
            DirectX::SimpleMath::Vector3 remoteSpawn =
                (remoteID == 0)
                ? DirectX::SimpleMath::Vector3(0.0f, -1.0f, -15.0f)
                : DirectX::SimpleMath::Vector3(0.0f, -1.0f, 15.0f);
            world.GetRemotePlayer()->SnapTo(remoteSpawn, 100);
        };

    // ラウンド開始: 入力凍結を解除する
    network.onRoundStart = [this]()
        {
            inInterval = false;
        };

    // サーバー切断: 試合未終了なら Disconnect 扱いにする
    network.onPeerDisconnected = [this]()
        {
            if (!finished)
            {
                resulttype = ResultType::Disconnect;
                finished = true;
            }
        };
    // マップ受信：Graphics が必要なので、ここでは保存だけして Update で構築する
    network.onMapData = [this](const MapDataPacket& p) 
        {
            pendingMap = p;
            hasPendingMap = true; 
            simWorld.obstacles.clear();
            for (int i = 0; i < p.count; ++i)
            {
                const MapObstacle& o = p.obstacles[i];
                FxAABB b;
                simWorld.obstacles.clear();
                for (int i = 0; i < p.count; ++i)
                {
                    const MapObstacle& o = p.obstacles[i];
                    FxAABB b;
                    b.min = { Fixed::FromRaw(o.cx - o.hx), Fixed::FromRaw(o.cy - o.hy), Fixed::FromRaw(o.cz - o.hz) };
                    b.max = { Fixed::FromRaw(o.cx + o.hx), Fixed::FromRaw(o.cy + o.hy), Fixed::FromRaw(o.cz + o.hz) };
                    simWorld.obstacles.push_back(b);
                }
                simWorld.obstacles.push_back(b);
            }
        };
}

void GameScene::Update(float dt, Graphics& g)
{
    network.Update();

    // マップ受信済みならここで障害物を構築（Graphics が要るため Update で）
    if (hasPendingMap)
    {
        world.SetObstacles(pendingMap, g);
        hasPendingMap = false;
    }

    // 決定論的移動シム（60Hz固定tick）
    simAccum += dt;
    const float TICK = 1.0f / 60.0f;
    while (simAccum >= TICK)
    {
        simAccum -= TICK;
        if (inInterval) continue;

        SimInput in{};
        if (Input::KeyDown('W'))      in.buttons |= BTN_FWD;
        if (Input::KeyDown('S'))      in.buttons |= BTN_BACK;
        if (Input::KeyDown('A'))      in.buttons |= BTN_LEFT;
        if (Input::KeyDown('D'))      in.buttons |= BTN_RIGHT;
        if (Input::KeyDown(VK_SPACE)) in.buttons |= BTN_JUMP;

        // カメラのヨーを Angle16 に量子化（0=+Z向き、+16384=+X向き）
        auto f = camera.GetForward();
        double yawRad = atan2((double)f.x, (double)f.z);
        in.yaw = (Angle16)(int32_t)llround(yawRad * (65536.0 / 6.283185307179586));

        SimStep(simState, in, simWorld);
        simTick++;

        // reconciliation history
        histInput[simTick & (HIST - 1)] = in;
        histState[simTick & (HIST - 1)] = simState;

        // redundancy history (newest first)
        histBtn[2] = histBtn[1]; histBtn[1] = histBtn[0]; histBtn[0] = in.buttons;
        histYaw[2] = histYaw[1]; histYaw[1] = histYaw[0]; histYaw[0] = in.yaw;

        if (gameStarted)
            network.SendPlayerInput(simTick, histBtn, histYaw);

        // 冗長送信用の履歴（[0]が最新）
        histBtn[2] = histBtn[1]; histBtn[1] = histBtn[0]; histBtn[0] = in.buttons;
        histYaw[2] = histYaw[1]; histYaw[1] = histYaw[0]; histYaw[0] = in.yaw;

        if (gameStarted)
            network.SendPlayerInput(simTick, histBtn, histYaw);
    }
    world.GetPlayer()->SetPosition(
        simState.pos.x.ToFloat(), simState.pos.y.ToFloat(), simState.pos.z.ToFloat());

    if (!inInterval)              // ← world.Update をガード
        world.Update(dt, camera);

    auto p = world.GetPlayerPosition();
    camera.SetPosition({ p.x, p.y + 1.5f, p.z });
    camera.Update(dt);

    weapon.Update(dt);

    if (!inInterval && Input::KeyDown(VK_LBUTTON))   // ← 射撃をガード
    {
        if (weapon.canShoot())
        {
            weapon.Shoot();

            // 視覚用のローカル弾生成
            world.GetBullets().emplace_back(
                camera.GetPosition(),
                camera.GetForward(),
                weapon.GetBulletSpeed());

            // 当たり判定はサーバーに委ねる
            uint32_t shootTime = static_cast<uint32_t>(GetTickCount64()) - gameStartTime;
            auto origin = camera.GetPosition() + camera.GetForward() * 0.1f; // ③ オリジン補正
            network.SendShootInput(
                shootTime,
                origin.x, origin.y, origin.z,
                camera.GetForward().x, camera.GetForward().y, camera.GetForward().z,
                weapon.GetBulletSpeed(),
                (uint32_t)world.GetRemotePlayer()->GetBufferMs());
        }
    }

    if (!inInterval && Input::KeyDown('R'))          // ← リロードをガード
        weapon.Reload();
    Debug::Log("Round  P0:" + std::to_string(p0Rounds) + "  P1:" + std::to_string(p1Rounds));
}

void GameScene::Draw(Graphics& g)
{
    world.Draw(g, camera);
    // ネットコード デバッグ表示
    if (auto* remote = world.GetRemotePlayer())
    {
        ImGui::Begin("NetDebug");
        ImGui::Text("RTT        : %u ms", network.GetRTT());
        ImGui::Text("Jitter     : %.1f ms", remote->GetJitterMs());
        ImGui::Text("Interp buf : %.1f ms", remote->GetBufferMs());
        ImGui::Text("ATD delta  : %u ms", atdDelta);
        ImGui::Text("Interacting: %s", atdInteracting ? "ON" : "OFF");
        ImGui::Text("Faster     : P%u", atdFasterID);
        ImGui::Text("Loss       : %.1f %%", remote->GetLossPct());
        ImGui::Text("Bandwidth  : %.1f KB/s", network.GetBandwidthKBps());
        ImGui::Text("Recv rate  : %.0f pkt/s", network.GetPktPerSec());
        ImGui::Text("FPS        : %.0f", ImGui::GetIO().Framerate);
        ImGui::Text("Reconciles : %d", reconcileCount);
        ImGui::End();

        ImGui::Begin("NetSim (server)");
        bool changed = false;
        changed |= ImGui::Checkbox("Enabled", &simEnabled);
        changed |= ImGui::RadioButton("P0", &simTarget, 0); ImGui::SameLine();
        changed |= ImGui::RadioButton("P1", &simTarget, 1);
        changed |= ImGui::SliderFloat("Latency ms", &simLatency, 0.0f, 300.0f);
        changed |= ImGui::SliderFloat("Jitter ms", &simJitter, 0.0f, 100.0f);
        changed |= ImGui::SliderFloat("Loss %", &simLoss, 0.0f, 30.0f);
        if (changed)
            network.SendNetSim((uint8_t)simTarget, simEnabled,
                (uint32_t)simLatency, (uint32_t)simJitter, (uint32_t)simLoss);
        ImGui::End();
        ImGui::Begin("Map (dev)");
        for (uint8_t i = 0; i < 2; ++i) {   // パターン数
            char label[16]; sprintf_s(label, "Pattern %d", i);
            if (ImGui::Button(label)) network.SendMapSelect(i);
            ImGui::SameLine();
        }
        ImGui::End();
    }

    DebugRenderer::Render(g, camera);

    g.DrawCrosshair();

    // HP 表示
    std::string hpText = "HP : " + std::to_string(world.GetPlayer()->GetHP());
    g.DrawTextUI(hpText, 50, 20);

    // 弾薬表示
    std::string ammoText =
        std::to_string(weapon.GetCurrentAmmo()) + " / " +
        std::to_string(weapon.GetReserveAmmo());
    g.DrawTextUI(ammoText, 50, 50);

    if (weapon.IsReloading())
        g.DrawTextUI("RELOADING...", 50, 80);

    // 弾のデバッグ表示
    for (auto& bullet : world.GetBullets())
    {
        DebugRenderer::DrawAABB(
            Collision::SetAABB(bullet.Getposition(), 0.2f, 0.2f, 0.2f));
    }
}

bool GameScene::IsFinished() const
{
    return finished;
}

SceneType GameScene::GetNextScene() const
{
    return SceneType::Result;
}

ResultType GameScene::GetResultType() const
{
    return resulttype;
}


