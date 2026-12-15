/**
 * @file BulletFx.h
 * @brief 撃った弾の見た目。銃口から着弾点までの線（曳光弾）、着弾の光、弾痕。
 */
#pragma once
#include <vector>
#include <SimpleMath.h>
#include "Collision/Collision.h"

class Graphics;
class Camera;

/**
 * @class BulletFx
 * @brief 撃った瞬間に着弾点を1回だけ求め、銃口からそこへ線を伸ばし、着いたら弾痕を残す。
 *        当たりの判定には使わない（試合の判定はサーバーが行う）。World が持つ。
 *        線と光で1回、弾痕で1回にまとめて描くので、弾が増えても描く回数は増えない
 */
class BulletFx
{
public:
    /// @brief 弾が当たった所
    struct Hit
    {
        float dist = 0.0f;                       ///< 出どころからの距離
        int   axis = -1;                         ///< 当たった面の向きの軸（0 が x、1 が y、2 が z）。-1 は面なし（人に当たった・空へ抜けた）
        float sign = 1.0f;                       ///< 面の外向きが、その軸の正か負か
        DirectX::SimpleMath::Vector3 lo, hi;     ///< 当たった箱の端。弾痕を面からはみ出させないために使う
    };

    void Initialize(Graphics& g);
    /// @brief マップの遮蔽物を覚える。床と外壁は決まった大きさなので渡さない
    void SetBoxes(const std::vector<Collision::AABB>& obstacles) { boxes = obstacles; }
    /// @brief 飛んでいる弾と弾痕を全部消す
    void Clear();

    /// @brief 目から弾の向きへ線を引き、最初に当たる床・壁・遮蔽物を探す。壁の上を越えたら axis が -1
    Hit FindWall(const DirectX::SimpleMath::Vector3& eye, const DirectX::SimpleMath::Vector3& dir) const;
    /// @brief 弾を1発出す
    /// @param local 画面の手前の銃から出る弾（自分か、観戦している人）。線は SetGunMuzzle の銃口から描くので、muzzle は目でよい
    void Fire(const DirectX::SimpleMath::Vector3& eye, const DirectX::SimpleMath::Vector3& muzzle,
        const DirectX::SimpleMath::Vector3& dir, const Hit& hit, float speed, bool local);

    /// @brief 画面の手前の銃の、今の銃口。動いたり向きを変えたりしても線が銃から離れないよう、描く前に毎フレーム渡す
    void SetGunMuzzle(const DirectX::SimpleMath::Vector3& p) { gunMuzzle = p; }

    void Update(float dt);
    /// @brief 不透明な物をすべて描いた後に呼ぶ。影の深度パスでは何もしない
    void Draw(Graphics& g, Camera& camera);

    /// @brief このフレームで床・壁・遮蔽物に着いた位置。着弾の音に使う
    const std::vector<DirectX::SimpleMath::Vector3>& GetImpacts() const { return impacts; }

private:
    struct Tracer
    {
        DirectX::SimpleMath::Vector3 from;        ///< 出どころ（銃口）
        DirectX::SimpleMath::Vector3 end;         ///< 着弾点
        Hit   hit;
        float length = 0.0f;    ///< 銃口から着弾点まで
        float flown = 0.0f;     ///< 飛んだ長さ
        float speed = 0.0f;
        float after = 0.0f;     ///< 着いてからの秒数
        bool  arrived = false;
        bool  local = false;
    };
    struct Mark
    {
        DirectX::SimpleMath::Vector3 pos;
        Hit   hit;
        float age = 0.0f;
        float seed = 0.0f;      ///< 形を変える種（0〜1）
    };

    void AddMark(const Tracer& t);

    DirectX::SimpleMath::Vector3 gunMuzzle;
    std::vector<Collision::AABB> boxes;
    std::vector<Tracer> tracers;
    std::vector<Mark> marks;      ///< 古い順
    std::vector<DirectX::SimpleMath::Vector3> impacts;
};
