#pragma once
#include "Sim/FixedMath.h"
#include <vector>
#include <cstdint>

/**
 * @file MoveSim.h
 * @brief Deterministic player movement simulation (shared client/server).
 *        Port of Player.cpp + World.cpp movement, in Q16.16 fixed point.
 *        Runs at a fixed 60 Hz tick. Integer math only.
 */

 /// @brief Axis-aligned box in fixed point.
struct FxAABB { FxVec3 min; FxVec3 max; };

/// @brief Input button bits for one tick.
enum : uint8_t
{
    BTN_FWD = 1,
    BTN_BACK = 2,
    BTN_LEFT = 4,
    BTN_RIGHT = 8,
    BTN_JUMP = 16,
    BTN_SHOOT = 32,
    BTN_RELOAD = 64,
};

/// @brief One tick of quantized input (this is what stage 3 will send).
struct SimInput
{
    uint8_t buttons = 0; ///< BTN_* bits
    Angle16 yaw = 0;     ///< view yaw; 0 faces +Z, +16384 faces +X
    Angle16 pitch = 0;   ///< view pitch; for shooting direction (not used by movement)
};

/// @brief Full player motion state.
struct SimState
{
    FxVec3 pos{};        ///< feet position
    FxVec3 vel{};
    bool   onGround = false;
    bool   prevJump = false;   ///< 前tickのジャンプボタン。押しっぱなしの連続ジャンプを防ぐ
};

/// @brief Static world for the sim: floor plane, outer walls, obstacles.
struct SimWorld
{
    Fixed floorY = Fixed::FromInt(-1);
    Fixed wallMinX = Fixed::FromInt(-19);
    Fixed wallMaxX = Fixed::FromInt(19);
    Fixed wallMinZ = Fixed::FromInt(-19);
    Fixed wallMaxZ = Fixed::FromInt(19);
    std::vector<FxAABB> obstacles;
};

/// @brief Movement constants, mirrors of the float values in Player.h.
namespace SimConst
{
    constexpr Fixed DT = Fixed::FromRatio(1, 60);
    constexpr Fixed MOVESPEED = Fixed::FromInt(10);    // 16 → 10
    constexpr Fixed MOVE_ACCEL = Fixed::FromInt(400);   // = 10 × 40
    constexpr Fixed FRICTION = Fixed::FromInt(40);    // 据え置き
    constexpr Fixed JUMP = Fixed::FromInt(11);   // 9 → 11
    constexpr Fixed GRAVITY = Fixed::FromInt(-60);  // 据え置き
    constexpr Fixed MAX_FALL = Fixed::FromInt(-40);   // -20 → -40
    constexpr Fixed HALF_W = Fixed::FromRatio(1, 4); ///< box half width 0.25
    constexpr Fixed HEIGHT = Fixed::FromInt(1);      ///< box height (feet..feet+1)
    constexpr Fixed EYE_HEIGHT = Fixed::FromRatio(3, 2);  // 1.5: feet -> eye
    constexpr Fixed GROUND_EPS = Fixed::FromRatio(1, 256); ///< ground probe depth (0.0039)
}

/// @brief Player collision box from feet position.
inline FxAABB PlayerBox(const FxVec3& p)
{
    return { { p.x - SimConst::HALF_W, p.y,                    p.z - SimConst::HALF_W },
             { p.x + SimConst::HALF_W, p.y + SimConst::HEIGHT, p.z + SimConst::HALF_W } };
}

/// @brief Strict AABB overlap test.
inline bool BoxOverlap(const FxAABB& a, const FxAABB& b)
{
    return a.min.x < b.max.x && a.max.x > b.min.x
        && a.min.y < b.max.y && a.max.y > b.min.y
        && a.min.z < b.max.z && a.max.z > b.min.z;
}

/**
 * @brief Advance the state by exactly one 60 Hz tick.
 *        Same code runs on client (prediction) and server (authority).
 */
inline void SimStep(SimState& s, const SimInput& in, const SimWorld& w)
{
    using namespace SimConst;

    // --- input direction from quantized yaw ---
    FxVec3 fwd{ FxSin(in.yaw), FX_ZERO,  FxCos(in.yaw) };
    FxVec3 right{ FxCos(in.yaw), FX_ZERO, -FxSin(in.yaw) };

    FxVec3 dir{ FX_ZERO, FX_ZERO, FX_ZERO };
    if (in.buttons & BTN_FWD)   dir = dir + fwd;
    if (in.buttons & BTN_BACK)  dir = dir - fwd;
    if (in.buttons & BTN_LEFT)  dir = dir - right;
    if (in.buttons & BTN_RIGHT) dir = dir + right;
    bool hasInput = (dir.x.raw != 0 || dir.z.raw != 0);
    if (hasInput) dir = FxNormalize(dir);

    // --- horizontal accel / friction / speed clamp (mirror of Player.cpp) ---
    // 摩擦は加速の「前」に掛ける。後に掛けると定常速度が
    // ACCEL×(1−FRICTION×DT)÷FRICTION になり、設定値の 1/3 しか出ない。
    if (s.onGround)
    {
        s.vel.x -= s.vel.x * FRICTION * DT;
        s.vel.z -= s.vel.z * FRICTION * DT;
    }
    s.vel.x += dir.x * MOVE_ACCEL * DT;
    s.vel.z += dir.z * MOVE_ACCEL * DT;
    Fixed hlen = FxLength({ s.vel.x, FX_ZERO, s.vel.z });
    if (hlen > MOVESPEED)
    {
        s.vel.x = s.vel.x / hlen * MOVESPEED;
        s.vel.z = s.vel.z / hlen * MOVESPEED;
    }

    // --- gravity / fall clamp / jump ---
    if (!s.onGround) s.vel.y += GRAVITY * DT;
    if (s.vel.y < MAX_FALL) s.vel.y = MAX_FALL;

    // ジャンプは押した瞬間だけ受け付ける。押しっぱなしだと着地のたびに跳ねてしまう。
    // prevJump は SimState に持たせ、サーバーとロールバックの両方で一致させる。
    bool jumpNow = (in.buttons & BTN_JUMP) != 0;
    if (s.onGround && jumpNow && !s.prevJump)
    {
        s.vel.y = JUMP;
        s.onGround = false;
    }
    s.prevJump = jumpNow;

    s.onGround = false; // re-established by floor/landing below

    // --- X axis: move, wall clamp, obstacle push-out ---
    s.pos.x += s.vel.x * DT;
    if (s.pos.x < w.wallMinX + HALF_W) { s.pos.x = w.wallMinX + HALF_W; s.vel.x = FX_ZERO; }
    if (s.pos.x > w.wallMaxX - HALF_W) { s.pos.x = w.wallMaxX - HALF_W; s.vel.x = FX_ZERO; }
    for (const FxAABB& o : w.obstacles)
    {
        if (!BoxOverlap(PlayerBox(s.pos), o)) continue;
        if (s.vel.x > FX_ZERO) s.pos.x = o.min.x - HALF_W;
        else if (s.vel.x < FX_ZERO) s.pos.x = o.max.x + HALF_W;
        s.vel.x = FX_ZERO;
    }

    // --- Y axis: move, floor, obstacle land/ceiling ---
    s.pos.y += s.vel.y * DT;
    if (s.pos.y <= w.floorY)
    {
        s.pos.y = w.floorY;
        s.vel.y = FX_ZERO;
        s.onGround = true;
    }
    for (const FxAABB& o : w.obstacles)
    {
        if (!BoxOverlap(PlayerBox(s.pos), o)) continue;
        if (s.vel.y < FX_ZERO) { s.pos.y = o.max.y; s.onGround = true; }
        else if (s.vel.y > FX_ZERO) { s.pos.y = o.min.y - SimConst::HEIGHT; }
        s.vel.y = FX_ZERO;
    }

    // --- Z axis: move, wall clamp, obstacle push-out ---
    s.pos.z += s.vel.z * DT;
    if (s.pos.z < w.wallMinZ + HALF_W) { s.pos.z = w.wallMinZ + HALF_W; s.vel.z = FX_ZERO; }
    if (s.pos.z > w.wallMaxZ - HALF_W) { s.pos.z = w.wallMaxZ - HALF_W; s.vel.z = FX_ZERO; }
    for (const FxAABB& o : w.obstacles)
    {
        if (!BoxOverlap(PlayerBox(s.pos), o)) continue;
        if (s.vel.z > FX_ZERO) s.pos.z = o.min.z - HALF_W;
        else if (s.vel.z < FX_ZERO) s.pos.z = o.max.z + HALF_W;
        s.vel.z = FX_ZERO;
    }
    // --- ground probe ---
    // 箱の上面にちょうど乗ると BoxOverlap の厳密不等号で重なりが消え、
    // onGround が 1tick おきに落ちる。そうなるとジャンプの立ち上がりが
    // 半分取りこぼされ、摩擦も半分しか掛からない。
    // 足元をわずかに探って接地を拾い直す。位置と速度は一切動かさない
    if (!s.onGround && s.vel.y <= FX_ZERO)
    {
        FxVec3 probe = s.pos;
        probe.y -= GROUND_EPS;

        if (probe.y <= w.floorY) s.onGround = true;
        else
        {
            FxAABB pb = PlayerBox(probe);
            for (const FxAABB& o : w.obstacles)
                if (BoxOverlap(pb, o)) { s.onGround = true; break; }
        }
    }
}