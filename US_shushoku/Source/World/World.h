/**
 * @file World.h
 * @brief ゲームワールドを管理するクラス。プレイヤー・RemotePlayer・Block・Bullet を保持する。
 */
#pragma once
#include <vector>
#include <memory>
#include "World/GameObject.h"
#include "Collision/Collider.h"
#include "World/Player.h"
#include "World/Camera.h"
#include "World/Bullet.h"
#include "World/Block.h"
#include "World/RemotePlayer.h"
#include"World/Obstacle.h"
#include "Net/Packets.h"

class Graphics;

/**
 * @class World
 * @brief ゲームオブジェクトの更新・描画・コライダー管理を行うクラス。
 *        Phase3 以降、当たり判定はサーバーが行うため弾とRemotePlayerの衝突処理を持たない。
 */
class World
{
public:
    /**
     * @brief ワールドを初期化する。ブロック・プレイヤー・RemotePlayer を生成する。
     * @param graphics グラフィクス参照
     */
    void Initialize(Graphics& graphics);

    /**
     * @brief 毎フレームの更新。プレイヤー移動・ブロック衝突・弾移動を処理する。
     * @param deltaTime フレーム時間
     * @param camera    カメラ参照
     */
    void Update(float deltaTime, Camera& camera);

    /// @brief ワールド内のオブジェクトを描画する。
    void Draw(Graphics& graphics, Camera& camera);

    /// @brief プレイヤーのポインタを返す。
    Player* GetPlayer();

    /// @brief プレイヤーのワールド座標を返す。
    DirectX::SimpleMath::Vector3 GetPlayerPosition() const;

    /// @brief 弾のリストへの参照を返す。
    std::vector<Bullet>& GetBullets();

    /// @brief RemotePlayer のポインタを返す。
    RemotePlayer* GetRemotePlayer();

    /// @brief このフレームで弾が壁に着弾した位置。GameScene が着弾音に使う。
    const std::vector<DirectX::SimpleMath::Vector3>& GetImpacts() const { return impacts; }

    /**
     * @brief playerID に基づいてスポーン位置を設定する。
     *        GameStart パケット受信後に呼ぶ。
     * @param playerID 0 or 1
     */
    void SetPlayerSpawn(int playerID);

    void SetObstacles(const MapDataPacket& p, Graphics& g);

private:
    std::vector<std::unique_ptr<Block>> blocks;
    std::unique_ptr<Player>             player;
    std::unique_ptr<RemotePlayer>       remotePlayer;
    std::vector<Bullet>                 bullets;
    std::vector<std::unique_ptr<Obstacle>> obstacles;
    /// @brief 今フレームの着弾位置。毎フレーム作り直す。
    std::vector<DirectX::SimpleMath::Vector3> impacts;
};

