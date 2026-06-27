#pragma once
#include <vector>
#include <memory>

#include "GameObject.h"
#include"Collider.h"
#include"Player.h"
#include"Camera.h"
#include"Bullet.h"
#include"Block.h"
#include"RemotePlayer.h"
#include "NetworkManager.h"

class Graphics;
class Block;


class World
{
public:

    void Initialize(Graphics& graphics,NetworkRole role);

    void Update(float deltaTime,Camera& camera);

    void Draw(Graphics& graphics, Camera& camera);

    std::vector<Collider*> GetColliders();

    Player* GetPlayer();

    DirectX::SimpleMath::Vector3 GetPlayerPosition() const;

    std::vector<Bullet>& GetBullets();

    RemotePlayer* GetRemotePlayer();

    std::function<void(int damage, bool isHeadshot)> onRemotePlayerDamaged;

private:

    std::vector<std::unique_ptr<Block>>blocks;
    std::unique_ptr<Player> player;
    std::unique_ptr<RemotePlayer> remotePlayer;
    std::vector<Bullet> bullets;

};

