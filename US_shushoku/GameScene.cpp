#include "GameScene.h"

#include "Graphics.h"
#include "Input.h"
#include "Collision.h"
#include "Enemy.h"
#include"DebugRenderer.h"
#include"Weapon.h"
#include"SceneType.h"

using namespace DirectX::SimpleMath;

GameScene::GameScene(Graphics& graphics,NetworkManager& net)
    : weapon(WeaponData()),network(net)
{
    world.Initialize(graphics);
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
            resulttype = ResultType::Clear;
            finished = true;
        };

    //�ؒf->��������
    network.onPeerDisconnected = [this]()
        {
            resulttype = ResultType::Disconnect;
            finished = true;
        };

    //�Q�[���I���p�P�b�g
    network.onGameEnd = [this](bool hostWin)
        {
            bool iWin = (network.GetRole() == NetworkRole::Host) ? hostWin : !hostWin;
            resulttype = iWin ? ResultType::Clear : ResultType::Gameover;
            finished = true;
        };
}

void GameScene::Update(float dt, Graphics& g)
{
    // ========================================
    // World�X�V
    // ========================================

    world.Update(
        dt,
        camera);

    // ========================================
    // Camera�X�V
    // ========================================

    camera.SetPosition(
        world.GetPlayerPosition());

    camera.Update(dt);

    // ========================================
    // Weapon�X�V
    // ========================================

    weapon.Update(dt);


    // ========================================
    // �ˌ�
    // ========================================

    if (Input::KeyDown(VK_LBUTTON))
    {
        if (weapon.canShoot())
        {
            weapon.Shoot();

            world.GetBullets().emplace_back(
                camera.GetPosition(),
                camera.GetForward(),
                weapon.GetBulletSpeed()
            );


        }
    }

    // ========================================
    // �����[�h
    // ========================================
    if (Input::KeyDown('R'))
    {
        //Debug::Log("Press R");

        weapon.Reload();
    }
    //�V�[���J�ڏ���
    Player* player =world.GetPlayer();

    if (player->IsDead())
    {
        resulttype =ResultType::Gameover;

        finished = true;
    }
    if (world.GetEnemies().empty())
    {
        resulttype = ResultType::Clear;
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


