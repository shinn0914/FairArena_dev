#include "GameScene.h"

#include "Graphics.h"
#include "Input.h"
#include "Collision.h"
#include "Enemy.h"
#include"DebugRenderer.h"
#include"Weapon.h"

using namespace DirectX::SimpleMath;

GameScene::GameScene(Graphics& graphics)
    : weapon(WeaponData())
{
    world.Initialize(graphics);
}

void GameScene::Update(float dt, Graphics& g)
{
    // ========================================
    // World更新
    // ========================================

    world.Update(
        dt,
        camera);

    // ========================================
    // Camera更新
    // ========================================

    camera.SetPosition(
        world.GetPlayerPosition());

    camera.Update(dt);

    // ========================================
    // Weapon更新
    // ========================================

    weapon.Update(dt);


    // ========================================
    // Enemy取得
    // ========================================

    auto enemies =
        world.GetEnemies();

    // ========================================
    // 射撃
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
    // リロード
    // ========================================
    if (Input::KeyDown('R'))
    {
        //Debug::Log("Press R");

        weapon.Reload();
    }
    //シーン遷移処理
    Player* player =world.GetPlayer();

    if (player->IsDead())
    {
        resulttype =ResultType::Gameover;

        finished = true;
    }
    if (enemies.empty())
    {
        resulttype =ResultType::Clear;
        finished = true;
    }
    Debug::Log(
        std::to_string(
            world.GetBullets().size()));
}

void GameScene::Draw(Graphics& g)
{
    world.Draw(g, camera);

    DebugRenderer::Render(g,camera);
    // FPS用クロスヘア
    g.DrawCrosshair();

    //PlayerHP表示
    Player* player = world.GetPlayer();

    std::string hpText = "HP : " + std::to_string(player->GetHP());

    g.DrawTextUI(hpText, 50, 20);

    //弾数表示
    std::string ammoText = std::to_string(weapon.GetCurrentAmmo()) + " / " + std::to_string(weapon.GetReserveAmmo());
    g.DrawTextUI(ammoText, 50, 50);
    //リロード中
    if (weapon.IsReloading())
    {
        g.DrawTextUI("RELOADING...", 50, 80);
    }

    //弾表示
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
