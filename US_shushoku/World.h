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
#include"RemotePlayer.h"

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

    RemotePlayer* GetRemotePlayer();

private:

    std::vector<std::unique_ptr<Block>>blocks;
    std::vector<std::unique_ptr<Enemy>>enemies;
    std::unique_ptr<Player> player;
    std::unique_ptr<RemotePlayer> remotePlayer;
    std::vector<Bullet> bullets;
};

