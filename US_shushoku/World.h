#pragma once
#include <vector>
#include <memory>

#include "GameObject.h"
#include"Collider.h"
#include"Player.h"
#include"Camera.h"
#include"Bullet.h"
#include"Enemy.h"
#include"Block.h"

class Graphics;
class Block;
class Enemy;


class World
{
public:

    void Initialize(Graphics& graphics);

    void Update(float deltaTime,Camera& camera);

    void Draw(Graphics& graphics, Camera& camera);

    std::vector<Collider*> GetColliders();

    std::vector<class Enemy*>GetEnemies();

    Player* GetPlayer();

    DirectX::SimpleMath::Vector3 GetPlayerPosition() const;

    std::vector<Bullet>& GetBullets();

private:

    std::vector<std::unique_ptr<Block>>blocks;
    std::vector<std::unique_ptr<Enemy>>enemies;
    std::unique_ptr<Player> player;
    std::vector<Bullet> bullets;
};

