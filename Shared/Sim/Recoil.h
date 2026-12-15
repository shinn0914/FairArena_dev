#pragma once
#include <cstdint>
#include "Sim/FixedMath.h"
#include "Sim/MoveSim.h"

/**
 * @file Recoil.h
 * @brief 撃った弾が、狙った向きからどれだけずれるか。
 *        リコイル：撃ち続けると、決まった形でずれる。形は毎回同じなので、覚えて逆へ動かせば抑えられる。
 *                  クライアントの予測とサーバーの判定で、同じ値になる。
 *        ばらつき：走りながら・跳びながら撃つと、でたらめにずれる。止まって撃てば 0。
 *                  どちらへずれるかはサーバーだけが決める（クライアントが計算できると、打ち消すチートが作れる）。
 */

 /// @brief 狙いからのずれ。単位は Angle16（182 が約1°）。yaw は右が正、pitch は上が正
struct AimOffset
{
    int32_t yaw = 0;
    int32_t pitch = 0;
};

namespace Recoil
{
    /// リコイルの進みの単位。8 で1発分（戻る途中の、発の間も表せるように細かくする）
    constexpr int UNIT = 8;
    constexpr int SHOTS = 30;                      ///< 形の長さ（マガジン1つ分）
    constexpr uint32_t RESET_TICKS = 18;           ///< 撃てるのに撃たないまま、この tick 数で必ず元に戻る（0.3秒）
    constexpr uint32_t FADE_PER_TICK = 1;          ///< それとは別に、1 tick ごとに戻る量。0.2秒ずつ空けた単発ならずれない

    /// @brief 撃ち続けたときの n 発目のずれ（{ 右, 上 }）。1発目は必ず狙ったところへ飛ぶ。
    ///        10発目までは上へ、そのあとは高さを保って、左・右・左と大きく振れる
    constexpr AimOffset PATTERN[SHOTS] = {
        {    0,    0 }, {    9,  109 }, {  -18,  255 }, {  -18,  419 }, {   27,  582 }, {   73,  728 },
        {  109,  855 }, {  127,  946 }, {   91, 1019 }, {   18, 1074 }, {  -91, 1110 }, { -200, 1128 },
        { -309, 1138 }, { -382, 1128 }, { -419, 1119 }, { -400, 1128 }, { -309, 1147 }, { -182, 1156 },
        {  -36, 1147 }, {  109, 1138 }, {  255, 1128 }, {  364, 1138 }, {  437, 1156 }, {  455, 1165 },
        {  400, 1156 }, {  291, 1147 }, {  164, 1138 }, {   36, 1147 }, {  -73, 1156 }, { -164, 1165 },
    };

    /// @brief 今のリコイルの進み。撃たずにいると戻っていく
    /// @param recoil       最後に撃った後の進み（WeaponState.recoil）
    /// @param nextFireTick 次に撃てる tick。押し続けていればこの tick に撃つので、戻りは 0
    inline uint8_t Now(uint8_t recoil, uint32_t nextFireTick, uint32_t tick)
    {
        if (recoil == 0 || tick <= nextFireTick) return recoil;
        const uint32_t idle = tick - nextFireTick;
        if (idle >= RESET_TICKS) return 0;
        const uint32_t left = recoil * (RESET_TICKS - idle) / RESET_TICKS;
        const uint32_t fade = idle * FADE_PER_TICK;
        return (uint8_t)(left > fade ? left - fade : 0);
    }

    /// @brief 1発撃った後の進み
    inline uint8_t Add(uint8_t recoil)
    {
        const int next = recoil + UNIT;
        return (uint8_t)(next < SHOTS * UNIT ? next : SHOTS * UNIT);
    }

    /// @brief その進みのときの、弾のずれ（発の間はまっすぐつなぐ）
    inline AimOffset At(uint8_t recoil)
    {
        const int i = recoil / UNIT, f = recoil % UNIT;
        if (i >= SHOTS - 1) return PATTERN[SHOTS - 1];
        const AimOffset& a = PATTERN[i];
        const AimOffset& b = PATTERN[i + 1];
        return { a.yaw + (b.yaw - a.yaw) * f / UNIT, a.pitch + (b.pitch - a.pitch) * f / UNIT };
    }
}

namespace Spread
{
    constexpr int32_t RUN = 1274;   ///< 最高速で走りながら撃ったときの、ずれの最大（約 7°）
    constexpr int32_t AIR = 1820;   ///< 足が地面から離れているときの、ずれの最大（約 10°）

    /// @brief 今の動きで撃つと、最大でどれだけずれるか。0 ならまっすぐ飛ぶ
    inline int32_t Angle(const SimState& s)
    {
        if (!s.onGround) return AIR;
        const Fixed speed = FxLength({ s.vel.x, FX_ZERO, s.vel.z });
        if (speed <= SimConst::ACCURATE_SPEED) return 0;
        const Fixed t = (speed - SimConst::ACCURATE_SPEED) / (SimConst::MOVESPEED - SimConst::ACCURATE_SPEED);
        const int32_t a = (int32_t)(((int64_t)RUN * t.raw) >> 16);
        return a < RUN ? a : RUN;
    }

    /// @brief 円の中のどこか1点を選ぶ（どこも同じ確からしさ）。r1 と r2 は 32bit の乱数
    inline AimOffset Roll(int32_t angle, uint32_t r1, uint32_t r2)
    {
        const Fixed dist = FxSqrt(Fixed::FromRaw((int32_t)(r2 & 0xFFFF)));
        const int64_t d = ((int64_t)angle * dist.raw) >> 16;
        const Angle16 around = (Angle16)(r1 & 0xFFFF);
        return { (int32_t)((d * FxCos(around).raw) >> 16), (int32_t)((d * FxSin(around).raw) >> 16) };
    }
}
