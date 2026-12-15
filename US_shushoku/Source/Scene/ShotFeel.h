#pragma once
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <SimpleMath.h>
#include "Net/Packets.h"
#include "Sim/WeaponSim.h"
#include "World/Camera.h"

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
