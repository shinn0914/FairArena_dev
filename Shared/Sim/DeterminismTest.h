#pragma once
#include <cstdint>
#include "Sim/FixedMath.h"
#include "Sim/NetRand.h"
#include "Sim/WeaponSim.h"
#include "Sim/MoveSim.h"

/**
 * @file DeterminismTest.h
 * @brief Runs a fixed scenario through all deterministic math and returns a
 *        hash. If Windows client and Linux server print the same hash, the
 *        foundation is proven bit-identical.
 */

 /// @brief FNV-1a accumulation of a 32-bit value.
inline uint32_t HashU32(uint32_t h, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
    {
        h ^= (v >> (i * 8)) & 0xFF;
        h *= 16777619u;
    }
    return h;
}

/// @brief Run the full determinism scenario. Compare the result across platforms.
inline uint32_t RunDeterminismTest()
{
    uint32_t h = 2166136261u;

    // 1) Arithmetic sweep: mul/div/sqrt over signed ratios
    for (int i = -100; i <= 100; ++i)
    {
        Fixed a = Fixed::FromRatio(i * 37 + 11, 13);
        Fixed b = Fixed::FromRatio(i * 17 - 5, 7);
        h = HashU32(h, (uint32_t)(a * b).raw);
        if (b.raw != 0) h = HashU32(h, (uint32_t)(a / b).raw);
        h = HashU32(h, (uint32_t)FxSqrt(a.raw >= 0 ? a : -a).raw);
    }

    // 2) Trig sweep: every 17th angle over the full turn
    for (uint32_t a = 0; a < 65536; a += 17)
    {
        h = HashU32(h, (uint32_t)FxSin((Angle16)a).raw);
        h = HashU32(h, (uint32_t)FxCos((Angle16)a).raw);
    }

    // 3) PRNG stream
    NetRand rng(0xC0FFEE01u);
    for (int i = 0; i < 10000; ++i)
        h = HashU32(h, rng.NextU32());

    // 4) Mini physics loop: yaw-driven accel + gravity + ground clamp, 10k ticks
    FxVec3 pos{ FX_ZERO, FX_ZERO, FX_ZERO };
    FxVec3 vel{ FX_ZERO, FX_ZERO, FX_ZERO };
    const Fixed dt = Fixed::FromRatio(1, 60);
    const Fixed gravity = Fixed::FromInt(-20);
    const Fixed accel = Fixed::FromInt(30);
    const Fixed ground = Fixed::FromInt(-1);
    Angle16 yaw = 0;
    // 5) Weapon sim scenario: fire/reload over many ticks with varied input
    {
        WeaponState w;
        NetRand wr(0x5EED1234u);
        for (uint32_t t = 0; t < 5000; ++t)
        {
            SimInput in{};
            in.yaw = (Angle16)(t * 61);
            in.pitch = (Angle16)(t * 17);
            uint32_t r = wr.NextU32();
            if (r & 1)  in.buttons |= BTN_SHOOT;
            if (!(r & 6)) in.buttons |= BTN_RELOAD;
            FireEvent ev = WeaponStep(w, in, t);
            h = HashU32(h, (uint32_t)w.ammo);
            h = HashU32(h, w.nextFireTick);
            h = HashU32(h, w.reloadEndTick);
            if (ev.fired)
            {
                h = HashU32(h, (uint32_t)ev.dir.x.raw);
                h = HashU32(h, (uint32_t)ev.dir.y.raw);
                h = HashU32(h, (uint32_t)ev.dir.z.raw);
            }
        }
    }
    for (int i = 0; i < 10000; ++i)
    {
        yaw = (Angle16)(yaw + 331);
        FxVec3 dir{ FxCos(yaw), FX_ZERO, FxSin(yaw) };
        vel.x += dir.x * accel * dt;
        vel.z += dir.z * accel * dt;
        vel.y += gravity * dt;
        pos += vel * dt;
        if (pos.y < ground) { pos.y = ground; vel.y = FX_ZERO; }
        Fixed len = FxLength(FxVec3{ vel.x, FX_ZERO, vel.z });
        if (len > Fixed::FromInt(5))
        {
            vel.x = vel.x / len * Fixed::FromInt(5);
            vel.z = vel.z / len * Fixed::FromInt(5);
        }
    }
    h = HashU32(h, (uint32_t)pos.x.raw);
    h = HashU32(h, (uint32_t)pos.y.raw);
    h = HashU32(h, (uint32_t)pos.z.raw);
    h = HashU32(h, (uint32_t)vel.x.raw);
    h = HashU32(h, (uint32_t)vel.z.raw);
    // 6) Movement sim: run SimStep against a fixed world so MoveSim changes are covered.
    //    Sections 1-5 never touch SimStep, so a one-sided MoveSim.h edit used to slip
    //    through the hash check entirely.
    {
        SimWorld mw;
        FxAABB box;
        box.min = { Fixed::FromInt(-3), Fixed::FromInt(-1), Fixed::FromRatio(-3, 5) };
        box.max = { Fixed::FromInt(3),  Fixed::FromInt(2),  Fixed::FromRatio(3, 5) };
        mw.obstacles.push_back(box);

        SimState ms{};
        ms.pos = { FX_ZERO, Fixed::FromInt(-1), Fixed::FromInt(-10) };

        NetRand mr(0x1234ABCDu);
        for (uint32_t t = 0; t < 5000; ++t)
        {
            SimInput in{};
            in.yaw = (Angle16)(t * 97);
            uint32_t r = mr.NextU32();
            in.buttons = (uint8_t)(r & 0x0F);
            if ((r & 0x30) == 0x30) in.buttons |= BTN_JUMP;
            SimStep(ms, in, mw);
            h = HashU32(h, (uint32_t)ms.pos.x.raw);
            h = HashU32(h, (uint32_t)ms.pos.y.raw);
            h = HashU32(h, (uint32_t)ms.pos.z.raw);
            h = HashU32(h, (uint32_t)ms.vel.x.raw);
            h = HashU32(h, (uint32_t)ms.vel.z.raw);
            h = HashU32(h, ms.onGround ? 1u : 0u);
            h = HashU32(h, ms.prevJump ? 1u : 0u);
        }
    }
    return h;
}
