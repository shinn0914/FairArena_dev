#pragma once
#include "FixedMath.h"
#include "MoveSim.h"   // Angle16, SimInput, FxVec3

// 武器の状態。すべて tick 整数なので、クライアント予測とサーバー権威が
// ビット単位で一致する（弾数・連射間隔・リロードを浮動小数で持たない）。
struct WeaponState
{
    int      ammo = 30;           // マガジン内の残弾
    int      reserve = 90;        // 予備弾
    uint32_t nextFireTick = 0;    // この tick 以降でないと撃てない
    uint32_t reloadEndTick = 0;   // リロード完了 tick（0 = リロードしていない）
    bool     prevReload = false;  // リロードボタンの立ち上がり検出用
};

// 武器の定数（tick 換算）。60Hz 前提。
namespace WeaponConst
{
    constexpr uint32_t FIRE_INTERVAL = 6;    // 連射間隔 6tick = 0.1 秒
    constexpr uint32_t RELOAD_TICKS = 120;  // リロード 120tick = 2 秒
    constexpr int      MAG_SIZE = 30;
}

// 1tick 分の射撃イベント（この tick に発砲が成立したか）。
// サーバーはこれを見てラグ補償ヒット判定を行う。
struct FireEvent
{
    bool    fired = false;   // この tick に発砲したか
    FxVec3  dir{};           // 発砲方向（yaw/pitch から生成、正規化済み）
};

// yaw/pitch から発砲方向ベクトルを作る（決定論・整数三角関数）。
// yaw: 0=+Z, +16384=+X。pitch: 0=水平, 正で上向き。
inline FxVec3 AimDir(Angle16 yaw, Angle16 pitch)
{
    Fixed cp = FxCos(pitch);
    // 水平成分に cos(pitch) を掛け、垂直に sin(pitch)
    FxVec3 d{ FxSin(yaw) * cp, FxSin(pitch), FxCos(yaw) * cp };
    return FxNormalize(d);
}

// 武器状態を 1tick 進める。移動の SimStep と同じく「純関数・固定tick」。
// クライアント（予測）とサーバー（権威）が同一コードを呼ぶ。
// @param tick この入力の tick 番号（絶対値）
// @return この tick に成立した発砲イベント
inline FireEvent WeaponStep(WeaponState& w, const SimInput& in, uint32_t tick)
{
    FireEvent ev{};

    // --- リロード完了処理 ---
    if (w.reloadEndTick != 0 && tick >= w.reloadEndTick)
    {
        int need = WeaponConst::MAG_SIZE - w.ammo;
        int take = (need < w.reserve) ? need : w.reserve;
        w.ammo += take;
        w.reserve -= take;
        w.reloadEndTick = 0;
    }

    bool reloading = (w.reloadEndTick != 0);

    // --- リロード開始（ボタンの立ち上がりのみ）---
    bool reloadBtn = (in.buttons & BTN_RELOAD) != 0;
    if (reloadBtn && !w.prevReload && !reloading
        && w.ammo < WeaponConst::MAG_SIZE && w.reserve > 0)
    {
        w.reloadEndTick = tick + WeaponConst::RELOAD_TICKS;
        reloading = true;
    }
    w.prevReload = reloadBtn;

    // --- 発砲判定 ---
    bool shootBtn = (in.buttons & BTN_SHOOT) != 0;
    if (shootBtn && !reloading && w.ammo > 0 && tick >= w.nextFireTick)
    {
        w.ammo--;
        w.nextFireTick = tick + WeaponConst::FIRE_INTERVAL;
        ev.fired = true;
        ev.dir = AimDir(in.yaw, in.pitch);
    }

    return ev;
}
