#pragma once
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <SimpleMath.h>
#include "Net/Packets.h"
#include "Sim/WeaponSim.h"
#include "World/Camera.h"
#include "App/GameSettings.h"

/**
 * @file ShotFeel.h
 * @brief 撃ったときの見た目（試合・射撃場・リプレイで共通）。視点の小さな跳ね、照準の開き、曳光弾の向き。
 *        当たりの判定には使わない。
 */

 /// @brief 固定小数の向きを、描画用のベクトルにする
inline DirectX::SimpleMath::Vector3 ToVector(const FxVec3& v)
{
    return { v.x.ToFloat(), v.y.ToFloat(), v.z.ToFloat() };
}

/// @brief 見た目のばらつきを選ぶ。試合の本当のばらつきは、サーバーだけが決める
inline AimOffset VisualSpread(int32_t angle)
{
    const uint32_t r1 = ((uint32_t)rand() << 15) ^ (uint32_t)rand();
    const uint32_t r2 = ((uint32_t)rand() << 15) ^ (uint32_t)rand();
    return Spread::Roll(angle, r1, r2);
}

/// @brief ほかの人が撃った弾の、曳光弾の向き。リコイルは届いた値から、ばらつきは走る速さから見た目だけ作る
/// @param v     届いた見た目（fired が 0 でないこと）
/// @param speed その人の水平の速さ（RemotePlayer::GetSpeed）
inline DirectX::SimpleMath::Vector3 TracerDir(const PlayerView& v, float speed)
{
    SimState s{};
    s.onGround = true;
    s.vel.x = Fixed::FromRaw((int32_t)((speed < 10.0f ? speed : 10.0f) * 65536.0f));
    return ToVector(ShotDir(v.yaw, v.pitch, (uint8_t)(v.fired - 1), VisualSpread(Spread::Angle(s))));
}

/// @brief 画面の手前の銃の置き方と、その銃口（試合・射撃場・リプレイで共通）
namespace ViewGun
{
    constexpr float FOV = 45.0f;          ///< 手前の銃だけの縦の視野角。世界の視野角を変えても銃の見え方は変わらない
    constexpr float FLASH_SIZE = 0.07f;   ///< 銃口の光の大きさ（Muzzle が返す近さに合わせた値）

    /// @brief カメラから見た、銃の置き方
    /// @param kick 反動。撃った瞬間が 1、戻ると 0
    inline DirectX::XMMATRIX Place(float kick)
    {
        using namespace DirectX;
        return XMMatrixScaling(0.10f, 0.10f, 0.10f) *
            XMMatrixRotationY(-XM_PIDIV2 + 0.1f) *
            XMMatrixRotationX(-kick * 0.12f) *                         // 銃口を跳ね上げる
            XMMatrixTranslation(0.18f, -0.15f, 0.35f - kick * 0.06f);  // 後ろへ引く
    }

    /// @brief 世界の視野角で描くと、画面でちょうど銃の先に重なる位置（ワールド座標）。銃口の光と、弾の線の出どころに使う
    inline DirectX::SimpleMath::Vector3 Muzzle(const Camera& camera, float aspect, float kick)
    {
        using namespace DirectX;
        const XMVECTOR TIP = XMVectorSet(2.92f, 0.54f, 0.0f, 1.0f);   // 模型（AssaultRifle_1.obj）の銃身の先
        XMFLOAT3 v;
        XMStoreFloat3(&v, XMVector3Transform(TIP, Place(kick)));

        // 銃と世界では視野角が違い、同じ位置でも画面の別の所に映る。その比だけ横と縦を広げる
        XMFLOAT4X4 gun, scene;
        XMStoreFloat4x4(&gun, camera.GetProjectionMatrixFov(aspect, FOV));
        XMStoreFloat4x4(&scene, camera.GetProjectionMatrix(aspect));
        v.x *= gun._11 / scene._11;
        v.y *= gun._22 / scene._22;

        // 視線に沿って近くへ寄せる（画面での位置は変わらない）。遠いままだと、壁のそばで壁の中に入って隠れる
        const float s = 0.3f / v.z;
        return XMVector3Transform(XMVectorSet(v.x * s, v.y * s, v.z * s, 1.0f),
            XMMatrixInverse(nullptr, camera.GetViewMatrix()));
    }
}

/**
 * @class ShotFeel
 * @brief 自分の視点の跳ねと、照準の開き。毎フレーム、今の状態から決めた行き先へなめらかに寄せる
 */
class ShotFeel
{
public:
    /// @brief 1フレーム進めて、視点の跳ねをカメラに入れる
    /// @param tick   次に進める tick
    /// @param active 自分で撃てる状態か。倒れている・観戦している間は false（元に戻していく）
    void Update(float dt, Camera& camera, const SimState& sim, const WeaponState& weapon, uint32_t tick, bool active)
    {
        float toYaw = 0.0f, toPitch = 0.0f, toSpread = 0.0f, toBloom = 0.0f;
        if (active)
        {
            const uint8_t recoil = Recoil::Now(weapon.recoil, weapon.nextFireTick, tick);
            const AimOffset kick = Recoil::At(recoil);
            toYaw = kick.yaw * RADIAN * VIEW_KICK;
            toPitch = kick.pitch * RADIAN * VIEW_KICK;
            toSpread = Spread::Angle(sim) * RADIAN;
            const float shots = (float)recoil / Recoil::UNIT;
            toBloom = (shots < BLOOM_SHOTS ? shots : BLOOM_SHOTS) * BLOOM_PIXELS;
        }
        const float k = 1.0f - expf(-dt * FOLLOW);
        kickYaw += (toYaw - kickYaw) * k;
        kickPitch += (toPitch - kickPitch) * k;
        spread += (toSpread - spread) * k;
        bloom += (toBloom - bloom) * k;
        camera.SetViewKick(kickYaw, kickPitch);
    }

    /// @brief 照準の真ん中から線までのすき間（HUD の座標）。ばらつきの分は、弾が飛びうる範囲と同じ広さになる
    float CrosshairGap(const Camera& camera, float aspect) const
    {
        if (!GameSettings::Get().firingError) return BASE_GAP;   // 設定で「動かない」にしたら、いつも固定
        DirectX::XMFLOAT4X4 p;
        DirectX::XMStoreFloat4x4(&p, camera.GetProjectionMatrix(aspect));
        return BASE_GAP + bloom + 360.0f * p._22 * tanf(spread);
    }

    static constexpr float BASE_GAP = 4.0f;       ///< 止まっているときのすき間

private:
    static constexpr float RADIAN = DirectX::XM_2PI / 65536.0f;   ///< Angle16 の値 → ラジアン
    static constexpr float VIEW_KICK = 0.2f;      ///< 弾のずれのうち、視点も一緒に動かす割合
    static constexpr float FOLLOW = 30.0f;        ///< 行き先へ寄せる速さ（1秒あたり）
    static constexpr float BLOOM_SHOTS = 6.0f;    ///< 照準の開きが止まる発数
    static constexpr float BLOOM_PIXELS = 1.5f;   ///< 1発ごとの照準の開き

    float kickYaw = 0.0f, kickPitch = 0.0f;   ///< 視点の跳ね（ラジアン）
    float spread = 0.0f;                      ///< ばらつきの広さ（ラジアン）
    float bloom = 0.0f;                       ///< 撃ち続けたときの照準の開き
};
