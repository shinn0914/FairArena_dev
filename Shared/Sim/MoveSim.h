#pragma once
#include "Sim/FixedMath.h"
#include <vector>
#include <cstdint>

/**
 * @file MoveSim.h
 * @brief 決定論のプレイヤー移動シミュレーション（クライアントとサーバーで共通）。
 *        Player.cpp と World.cpp の移動を、Q16.16 の固定小数点に移したもの。
 *        60Hz の決まった tick で動く。整数の計算だけを使う。
 */

 /// @brief 固定小数点の、軸に平行な箱。
struct FxAABB { FxVec3 min; FxVec3 max; };

/// @brief 1 tick 分の入力のボタンのビット。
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

/// @brief 1 tick 分の量子化した入力（段階3 から、これを送っている）。
struct SimInput
{
    uint8_t buttons = 0; ///< BTN_* のビット
    Angle16 yaw = 0;     ///< 視点の左右の向き。0 で +Z、+16384 で +X を向く
    Angle16 pitch = 0;   ///< 視点の上下の向き。射撃の向きに使う（移動では使わない）
};

/// @brief プレイヤーの動きの状態すべて。
struct SimState
{
    FxVec3 pos{};        ///< 足元の位置
    FxVec3 vel{};
    bool   onGround = false;
    bool   prevJump = false;   ///< 前tickのジャンプボタン。押しっぱなしの連続ジャンプを防ぐ
};

/// @brief シムの動かない世界：床の面、外周の壁、障害物。
struct SimWorld
{
    Fixed floorY = Fixed::FromInt(-1);
    Fixed wallMinX = Fixed::FromInt(-19);
    Fixed wallMaxX = Fixed::FromInt(19);
    Fixed wallMinZ = Fixed::FromInt(-19);
    Fixed wallMaxZ = Fixed::FromInt(19);
    std::vector<FxAABB> obstacles;
};

/// @brief 移動の定数。Player.h の float の値と同じにしてある。
namespace SimConst
{
    constexpr Fixed DT = Fixed::FromRatio(1, 60);
    constexpr Fixed MOVESPEED = Fixed::FromInt(10);    // 16 → 10
    // 止まって撃つ撃ち合いにするための2つ（版8）。前の 400 と 40 では、離しても 2 tick で止まり、
    // 反対のキーを押すと 1 tick で逆へ走り出すので、逆キーで止まる意味が無かった。
    // 今は、最高速から 30% を下回るまで、離すと 9 tick（150ms）、反対のキーなら 2 tick（33ms）
    constexpr Fixed MOVE_ACCEL = Fixed::FromInt(150);
    constexpr Fixed FRICTION = Fixed::FromInt(8);
    /// @brief これより遅いときは、この速さのつもりで摩擦を掛ける。摩擦は速さに比例するので、
    ///        これが無いと最後がいつまでも滑って止まりきらない
    constexpr Fixed STOP_SPEED = Fixed::FromInt(3);
    /// @brief 撃った弾がまっすぐ飛ぶ速さの上限（最高速の 30%）。これより速いとばらつく（Sim/Recoil.h）
    constexpr Fixed ACCURATE_SPEED = Fixed::FromInt(3);
    constexpr Fixed JUMP = Fixed::FromInt(11);   // 9 → 11
    constexpr Fixed GRAVITY = Fixed::FromInt(-60);  // 据え置き
    constexpr Fixed MAX_FALL = Fixed::FromInt(-40);   // -20 → -40
    constexpr Fixed HALF_W = Fixed::FromRatio(1, 4); ///< 箱の幅の半分 0.25
    constexpr Fixed HEIGHT = Fixed::FromInt(1);      ///< 箱の高さ（足元から足元+1 まで）
    constexpr Fixed EYE_HEIGHT = Fixed::FromRatio(3, 2);  // 1.5：足元から目まで
    constexpr Fixed GROUND_EPS = Fixed::FromRatio(1, 256); ///< 接地を探る深さ（0.0039）
}

/// @brief 足元の位置から、プレイヤーの当たりの箱を作る。
inline FxAABB PlayerBox(const FxVec3& p)
{
    return { { p.x - SimConst::HALF_W, p.y,                    p.z - SimConst::HALF_W },
             { p.x + SimConst::HALF_W, p.y + SimConst::HEIGHT, p.z + SimConst::HALF_W } };
}

/// @brief AABB の重なりの判定（接しているだけなら重ならない）。
inline bool BoxOverlap(const FxAABB& a, const FxAABB& b)
{
    return a.min.x < b.max.x && a.max.x > b.min.x
        && a.min.y < b.max.y && a.max.y > b.min.y
        && a.min.z < b.max.z && a.max.z > b.min.z;
}

/**
 * @brief 状態を、ちょうど 60Hz の1 tick 分進める。
 *        同じコードがクライアント（予測）とサーバー（権威）で動く。
 */
inline void SimStep(SimState& s, const SimInput& in, const SimWorld& w)
{
    using namespace SimConst;

    // --- 量子化した向きから、入力の方向を出す ---
    FxVec3 fwd{ FxSin(in.yaw), FX_ZERO,  FxCos(in.yaw) };
    FxVec3 right{ FxCos(in.yaw), FX_ZERO, -FxSin(in.yaw) };

    FxVec3 dir{ FX_ZERO, FX_ZERO, FX_ZERO };
    if (in.buttons & BTN_FWD)   dir = dir + fwd;
    if (in.buttons & BTN_BACK)  dir = dir - fwd;
    if (in.buttons & BTN_LEFT)  dir = dir - right;
    if (in.buttons & BTN_RIGHT) dir = dir + right;
    bool hasInput = (dir.x.raw != 0 || dir.z.raw != 0);
    if (hasInput) dir = FxNormalize(dir);

    // --- 水平の加速・摩擦・速度の上限（Player.cpp と同じ） ---
    // 摩擦は加速の「前」に掛ける。後に掛けると定常速度が
    // ACCEL×(1−FRICTION×DT)÷FRICTION になり、設定値の 1/3 しか出ない。
    if (s.onGround)
    {
        const Fixed speed = FxLength({ s.vel.x, FX_ZERO, s.vel.z });
        const Fixed drop = (speed < STOP_SPEED ? STOP_SPEED : speed) * FRICTION * DT;   // この tick で落とす速さ
        if (speed <= drop)
        {
            s.vel.x = FX_ZERO;
            s.vel.z = FX_ZERO;
        }
        else
        {
            const Fixed keep = (speed - drop) / speed;
            s.vel.x = s.vel.x * keep;
            s.vel.z = s.vel.z * keep;
        }
    }
    s.vel.x += dir.x * MOVE_ACCEL * DT;
    s.vel.z += dir.z * MOVE_ACCEL * DT;
    Fixed hlen = FxLength({ s.vel.x, FX_ZERO, s.vel.z });
    if (hlen > MOVESPEED)
    {
        s.vel.x = s.vel.x / hlen * MOVESPEED;
        s.vel.z = s.vel.z / hlen * MOVESPEED;
    }

    // --- 重力・落下速度の上限・ジャンプ ---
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

    s.onGround = false; // 下の床と着地の処理で、もう一度決める

    // --- X 軸：移動、壁で止める、障害物から押し出す ---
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

    // --- Y 軸：移動、床、障害物への着地と天井 ---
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

    // --- Z 軸：移動、壁で止める、障害物から押し出す ---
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
    // --- 接地を探る ---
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