#include "GameScene.h"

#include "Graphics.h"
#include "Input.h"
#include "Collision.h"
#include"DebugRenderer.h"
#include"Weapon.h"
#include"SceneType.h"

using namespace DirectX::SimpleMath;

GameScene::GameScene(Graphics& graphics,NetworkManager& net)
    : weapon(WeaponData()),network(net)
{
    world.Initialize(graphics,net.GetRole());
    SetNetworkCallbacks();
}

void GameScene::SetNetworkCallbacks()
{
    //����̈ʒu����M->RemotePlayer�ɓK�p
    network.onPlayerState = [this](const PlayerStatePacket& p)
        {
            auto* remote = world.GetRemotePlayer();
            if (remote)
            {
                remote->SetNetworkState(
                    { p.x,p.y,p.z },
                    remote->GetHP());
            }
        };

     //����̎ˌ�����M->�����̃��[���h�ɒe�𐶐�
    network.onShootEvent = [this](const ShootEventPacket& p)
        {
            world.GetBullets().emplace_back(
                Vector3(p.originX, p.originY, p.originZ),
                Vector3(p.dirX, p.dirY, p.dirZ),
                p.speed);
        };

    //�_���[�W��M->�����̃v���C���[�ɓK�p
    network.onDamageEvent = [this](const DamageEventPacket& p)
        {
            world.GetPlayer()->Damage(p.damage);
        };

    //���肪���S->�N���A
    network.onDeadEvent = [this]()
        {
            resulttype = ResultType::Gameover;
            finished = true;
        };

    //�ؒf->��������
    network.onPeerDisconnected = [this]()
        {
            if (!finished&&winTimer<0.0f)
            {
                resulttype = ResultType::Disconnect;
                finished = true;
            }
        };

    //�Q�[���I���p�P�b�g
    network.onGameEnd = [this](bool hostWin)
        {
            bool iWin = (network.GetRole() == NetworkRole::Host) ? hostWin : !hostWin;
            resulttype = iWin ? ResultType::Clear : ResultType::Gameover;
            finished = true;
        };

    world.onRemotePlayerDamaged = [this](int damage ,bool isHeadshot)
        {
            network.SendDamageEvent(damage,isHeadshot);

            auto* remote = world.GetRemotePlayer();
            if (remote) remote->Damage(damage);

            if (remote && remote->IsDead())
            {
                network.SendDeadEvent();
                resulttype = ResultType::Clear;
                winTimer = 0.5f;// 0.5秒待ってから遷移
            }
        };
}

void GameScene::Update(float dt, Graphics& g)
{
    // ========================================
    // ネットワーク受信処理
    // ========================================

    /// @note 毎フレーム呼び出してパケットを処理する
    network.Update();

    // ========================================
    // World更新
    // ========================================

    world.Update(dt, camera);

    // ========================================
    // Camera更新
    // ========================================

    camera.SetPosition(world.GetPlayerPosition());
    camera.Update(dt);

    // ========================================
    // Weapon更新
    // ========================================

    weapon.Update(dt);

    // ========================================
    // 自分の位置を毎フレーム送信
    // ========================================

    /// @note RemotePlayer の位置同期に使用する
    auto pos = world.GetPlayerPosition();
    auto vel = world.GetPlayer()->GetVelocity();
    network.SendPlayerState(
        pos.x, pos.y, pos.z,
        vel.x, vel.y, vel.z);

    // ========================================
    // 射撃
    // ========================================

    if (Input::KeyDown(VK_LBUTTON))
    {
        if (weapon.canShoot())
        {
            weapon.Shoot();

            /// @note 射撃イベントを相手に送信する
            network.SendShootEvent(
                camera.GetPosition().x, camera.GetPosition().y, camera.GetPosition().z,
                camera.GetForward().x, camera.GetForward().y, camera.GetForward().z,
                weapon.GetBulletSpeed());

            world.GetBullets().emplace_back(
                camera.GetPosition(),
                camera.GetForward(),
                weapon.GetBulletSpeed());
        }
    }

    // ========================================
    // リロード
    // ========================================

    if (Input::KeyDown('R'))
    {
        weapon.Reload();
    }

    // ========================================
    // シーン遷移判定
    // ========================================

    Player* player = world.GetPlayer();

    if (player->IsDead())
    {
        resulttype = ResultType::Gameover;
        finished = true;
    }

    if (winTimer > 0.0f)
    {
        winTimer -= dt;
        if (winTimer <= 0.0f)
            finished = true;
    }
}

void GameScene::Draw(Graphics& g)
{
    world.Draw(g, camera);

    DebugRenderer::Render(g,camera);
    // FPS�p�N���X�w�A
    g.DrawCrosshair();

    //PlayerHP�\��
    Player* player = world.GetPlayer();

    std::string hpText = "HP : " + std::to_string(player->GetHP());

    g.DrawTextUI(hpText, 50, 20);

    //�e���\��
    std::string ammoText = std::to_string(weapon.GetCurrentAmmo()) + " / " + std::to_string(weapon.GetReserveAmmo());
    g.DrawTextUI(ammoText, 50, 50);
    //�����[�h��
    if (weapon.IsReloading())
    {
        g.DrawTextUI("RELOADING...", 50, 80);
    }

    //�e�\��
    auto& bullets =
        world.GetBullets();

    for (auto& bullet : bullets)
    {
        auto pos =
            bullet.Getposition();

        DebugRenderer::DrawAABB(
            Collision::SetAABB(
                pos,
                0.2f,
                0.2f,
                0.2f));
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


