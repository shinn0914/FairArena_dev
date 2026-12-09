/**
 * @file TitleEffects.h
 * @brief タイトルの背景の試合に足す、撃ったときの細かい動き。薬莢（運動と衝突）と火花（パーティクル）。
 */
#pragma once
#include <vector>
#include <random>
#include <d3d11.h>
#include <wrl/client.h>
#include <SimpleMath.h>
#include "Net/Packets.h"

class Graphics;
class Camera;

/**
 * @class TitleEffects
 * @brief 撃つたびに、銃の右横から薬莢を飛ばし、銃口と、弾が当たった床・壁・遮蔽物に火花を散らす。
 *        薬莢は重力で落ち、床・壁・遮蔽物の箱で跳ね返り、遅くなったら横に寝て止まる。
 *        火花は当たった面で跳ね返る向きへ散り、重力で落ちながら冷めて（白→橙→赤）消える。
 *        見た目だけで、試合の結果には関わらない。TitleStage が持つ
 */
class TitleEffects
{
public:
    /// @brief 薬莢の形（八角柱）を作る
    void Initialize(Graphics& g);
    /// @brief 当たる箱（マップの遮蔽物）を覚える。会場の床と壁は決まった大きさなので持たない
    void SetObstacles(const MapDataPacket& map);
    /// @brief 場面が変わるとき。薬莢も火花も消す
    void Clear();

    /// @brief 撃ったとき
    /// @param muzzle      銃口（銃口の火花と薬莢の出どころ）
    /// @param from        弾の出どころ（曳光弾と同じ）
    /// @param dir         弾の向き（長さ 1）
    /// @param bulletSpeed 弾の速さ。当たる所に着く時刻を出すのに使う
    void OnShot(const DirectX::SimpleMath::Vector3& muzzle, const DirectX::SimpleMath::Vector3& from,
        const DirectX::SimpleMath::Vector3& dir, float bulletSpeed);

    void Update(float dt);

    /// @brief 薬莢を描く。影の深度パスでも呼ぶ（床に小さな影が落ちる）
    void DrawCasings(Graphics& g, Camera& camera);
    /// @brief 火花・当たった所の光・薬莢のきらめきを、光を足して描く。不透明な物をすべて描いた後に呼ぶ
    void DrawSparks(Graphics& g, Camera& camera);

private:
    struct Box { DirectX::SimpleMath::Vector3 min, max; };

    struct Casing
    {
        DirectX::SimpleMath::Vector3 pos;
        DirectX::SimpleMath::Vector3 vel;
        DirectX::SimpleMath::Quaternion rot;   ///< 向き。薬莢の長さの向きは、形の +X
        DirectX::SimpleMath::Vector3 spin;     ///< 回る速さ（ワールドの軸の向き × rad/s）
        bool resting = false;                  ///< 止まって寝ている（もう動かさない）
    };

    struct Spark
    {
        DirectX::SimpleMath::Vector3 pos;
        DirectX::SimpleMath::Vector3 vel;
        float life;      ///< 残りの秒数
        float maxLife;   ///< 出たときの秒数（冷め方の割合に使う）
        float width;     ///< 光の線の太さ
    };

    /// @brief 弾が当たる所。弾が着くまで待ち、着いたら火花を散らして、少しの間光らせる
    struct Impact
    {
        DirectX::SimpleMath::Vector3 pos;      ///< 当たった点
        DirectX::SimpleMath::Vector3 normal;   ///< 当たった面の外向き
        DirectX::SimpleMath::Vector3 dir;      ///< 弾の向き
        float wait;                            ///< 弾が着くまでの秒数
        float age;                             ///< 着いてからの秒数（着くまでは -1）
    };

    /// @brief 弾の線が最初に当たる所（遮蔽物に入る所か、会場の床・壁から出る所）。壁の上を越える弾は当たらない
    bool FindHit(const DirectX::SimpleMath::Vector3& from, const DirectX::SimpleMath::Vector3& dir,
        DirectX::SimpleMath::Vector3& point, DirectX::SimpleMath::Vector3& normal, float& dist) const;
    void Burst(const Impact& im);
    void AddSpark(const DirectX::SimpleMath::Vector3& pos, const DirectX::SimpleMath::Vector3& vel, float life, float width);
    /// @brief 決まった短い刻みで、薬莢と火花を進める
    void Step(float h);
    void Collide(Casing& c);
    /// @brief 面（外向き n）に当たった薬莢を跳ね返す。床か箱の上で遅くなったら寝かせる
    void Bounce(Casing& c, const DirectX::SimpleMath::Vector3& n);
    float Rand(float a, float b);
    /// @brief でたらめな向き（長さ 1）
    DirectX::SimpleMath::Vector3 RandomDir();

    std::vector<Box> boxes;
    std::vector<Casing> casings;
    size_t oldest = 0;           ///< 薬莢が上限まで増えたら、ここから順に置き換える
    std::vector<Spark> sparks;
    std::vector<Impact> impacts;
    float stepLeft = 0.0f;       ///< まだ進めていない時間
    std::mt19937 rng{ 7 };

    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;   ///< 薬莢の形
    UINT vertexCount = 0;
};
