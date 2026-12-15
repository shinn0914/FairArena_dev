/**
 * @file World.h
 * @brief ゲームワールドを管理するクラス。プレイヤー・RemotePlayer・マップと弾の見た目を保持する。
 */
#pragma once
#include <vector>
#include <memory>
#include "World/GameObject.h"
#include "Collision/Collider.h"
#include "World/Player.h"
#include "World/Camera.h"
#include "World/BulletFx.h"
#include "World/MapMesh.h"
#include "World/RemotePlayer.h"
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
     * @brief ワールドを初期化する。マップ・プレイヤー・RemotePlayer を生成する。
     * @param graphics    グラフィクス参照
     * @param remoteCount 作っておく相手の数。試合は自分以外の3人。タイトルで試合を流すときは、4人とも相手として描くので4
     */
    void Initialize(Graphics& graphics, int remoteCount = MAX_PLAYERS - 1);

    /**
     * @brief 毎フレームの更新。相手と、弾の見た目を進める。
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

    /// @brief 弾を1発、見た目だけ出す。着弾点（床・壁・遮蔽物か、当たりうる人）を求めて、銃口からそこへ線を伸ばす。
    ///        人に当たったら弾痕は残さない。当たったかどうかを決めるのはサーバー
    /// @param slot   撃った人の席。本人と味方には当たらない
    /// @param eye    撃った人の目。弾は本当はここから飛ぶ
    /// @param muzzle 線の出どころ（銃口）。local のときは使わない（SetGunMuzzle の銃口から描く）
    /// @param dir    弾の向き（長さ 1）
    /// @param local  画面の手前の銃から出る弾か（自分か、観戦している人）
    void Fire(int slot, const DirectX::SimpleMath::Vector3& eye, const DirectX::SimpleMath::Vector3& muzzle,
        const DirectX::SimpleMath::Vector3& dir, float speed, bool local);
    /// @brief 画面の手前の銃の、今の銃口（ViewGun::Muzzle）。Draw の前に毎フレーム渡す
    void SetGunMuzzle(const DirectX::SimpleMath::Vector3& p) { bulletFx.SetGunMuzzle(p); }
    /// @brief 飛んでいる弾と弾痕を全部消す（ラウンドの終わり・場面の切り替え）
    void ClearShots() { bulletFx.Clear(); }

    /// @brief 席 slot の相手。自分の席と、試合に無い席は nullptr
    RemotePlayer* GetRemotePlayer(int slot);
    /// @brief 相手のうち最初の1人（いなければ nullptr）。補間の遅れや受信の揺れは、全員が同じ
    ///        GameState から作るので誰のものも同じ値になる。ラグ補償の申告とデバッグ表示に使う
    RemotePlayer* AnyRemotePlayer();
    /// @brief 試合の席に合わせて相手を割り当てる（自分以外の席）。味方かどうかも決める。
    ///        GameStart と ResumeSession のときに呼ぶ（step4）。mySlot が -1 なら全員を相手にする（タイトルで試合を流すとき）。
    ///        そのときの色は、チーム 0 を味方（青）、ほかを敵（赤）にする
    void AssignRemotePlayers(int mySlot, GameMode mode);
    /// @brief 席 slot の相手を描かない（観戦中は、カメラがその人の体の中に入るため）。-1 で全員を描く
    void HideRemote(int slot) { hiddenSlot = slot; }

    /// @brief このフレームで弾が壁に着弾した位置。GameScene が着弾音に使う。
    const std::vector<DirectX::SimpleMath::Vector3>& GetImpacts() const { return bulletFx.GetImpacts(); }

    /// @brief 自分を出現地点（足元の x, z）へ置く。出現地点はサーバーが MapData で送る（step4）
    void SetPlayerSpawn(float x, float z);

    void SetObstacles(const MapDataPacket& p, Graphics& g);

private:
    MapMesh                             mapMesh;      ///< 床・外周の壁・遮蔽物・外の建物の見た目
    std::unique_ptr<Player>             player;
    /// @brief 相手。試合では自分以外の3人、タイトルで試合を流すときは4人。モデルの読み込みに時間がかかるので
    ///        最初に全部作り、試合が決まったら席へ割り当てる（step4）。作らなかった分は空のまま
    std::unique_ptr<RemotePlayer>       remotePlayers[MAX_PLAYERS];
    int remoteOfSlot[MAX_PLAYERS] = { -1, -1, -1, -1 };   ///< 席 → remotePlayers の番号（-1 は無し）
    int hiddenSlot = -1;                                  ///< 描かない相手の席（観戦中の人。-1 は無し）
    int ownSlot = -1;                                     ///< 自分の席（-1 は無し）
    GameMode gameMode = GameMode::Duel;                   ///< チーム分けに使う
    BulletFx                               bulletFx;      ///< 曳光弾と弾痕
    std::vector<Collision::AABB>           obstacles;     ///< 遮蔽物の箱
};

