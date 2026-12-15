#pragma once
#include <cstdint>
#include "Sim/FixedMath.h"
#include "Sim/MoveSim.h"   // Angle16, SimInput, FxVec3, BTN_*
#include "Sim/Recoil.h"

// 武器の種類ごとの定義（データ）。連射・弾数・リロード・ダメージをまとめる。
// 武器を増やすときは下の defs 配列に1行足すだけ。シムのコードは変更不要。
struct WeaponDef
{
    int      magSize;       // マガジン容量
    int      startReserve;  // 初期予備弾
    uint32_t fireInterval;  // 連射間隔(tick)  例: 6 = 0.1秒
    uint32_t reloadTicks;   // リロード時間(tick) 例: 120 = 2秒
    int      bodyDamage;    // 胴ダメージ
    int      headDamage;    // 頭ダメージ
};

// 武器ID → 定義。決定論なので両環境で同一テーブル。拡張はここに追加する。
inline const WeaponDef& GetWeaponDef(uint8_t id)
{
    static const WeaponDef defs[] = {
        // 0: ライフル。胴4発・頭2発・頭1発＋胴1発で倒れる（版8。前は胴10・頭30）
        { 30, 90, 6, 120, 25, 75 },
        // 将来の例) 1: SMG -> { 25, 100, 3, 90, 8, 24 },
    };
    int n = (int)(sizeof(defs) / sizeof(defs[0]));
    return defs[(id < n) ? id : 0];
}

// 武器の実行時状態。すべて tick 整数なのでクライアント予測とサーバー権威が
// ビット単位で一致する（弾数・連射間隔・リロードを浮動小数で持たない）。
struct WeaponState
{
    uint8_t  weaponId = 0;        // 装備中の武器（将来の切替に対応）
    int      ammo = 30;           // マガジン内の残弾
    int      reserve = 90;        // 予備弾
    uint32_t nextFireTick = 0;    // この tick 以降でないと撃てない
    uint32_t reloadEndTick = 0;   // リロード完了 tick（0 = リロードしていない）
    bool     prevReload = false;  // リロードボタンの立ち上がり検出用
    uint8_t  recoil = 0;          // 最後に撃った後の、リコイルの進み（8 で1発分。今の値は Recoil::Now で出す）
};

// weaponId に応じて弾数を初期化する（ラウンド開始・武器切替時に呼ぶ）。
inline void WeaponInit(WeaponState& w, uint8_t id)
{
    const WeaponDef& d = GetWeaponDef(id);
    w.weaponId = id;
    w.ammo = d.magSize;
    w.reserve = d.startReserve;
    w.nextFireTick = 0;
    w.reloadEndTick = 0;
    w.prevReload = false;
    w.recoil = 0;
}

// 1tick 分の射撃イベント（この tick に発砲が成立したか）。
// サーバーはこれを見てラグ補償ヒット判定を行う。
struct FireEvent
{
    bool   fired = false;   // この tick に発砲したか
    FxVec3 dir{};           // 発砲方向（yaw/pitch とリコイルから生成、正規化済み。ばらつきは入っていない）
    uint8_t recoil = 0;     // 撃ったときのリコイルの進み
};

// yaw/pitch から発砲方向ベクトルを作る（決定論・整数三角関数）。
// yaw: 0=+Z, +16384=+X。pitch: 0=水平, 正で上向き。
inline FxVec3 AimDir(Angle16 yaw, Angle16 pitch)
{
    Fixed cp = FxCos(pitch);
    FxVec3 d{ FxSin(yaw) * cp, FxSin(pitch), FxCos(yaw) * cp };
    return FxNormalize(d);
}

// 狙った向きに、リコイルとばらつきのずれを足した、弾の飛ぶ向き。上下は真上と真下で止める。
inline FxVec3 ShotDir(Angle16 yaw, Angle16 pitch, uint8_t recoil, const AimOffset& spread = {})
{
    const AimOffset kick = Recoil::At(recoil);
    int32_t p = (int16_t)pitch + kick.pitch + spread.pitch;
    if (p > ANGLE_QUARTER) p = ANGLE_QUARTER;
    if (p < -(int32_t)ANGLE_QUARTER) p = -(int32_t)ANGLE_QUARTER;
    return AimDir((Angle16)(yaw + kick.yaw + spread.yaw), (Angle16)p);
}

// 武器状態を 1tick 進める。移動の SimStep と同じく純関数・固定tick。
// クライアント（予測）とサーバー（権威）が同一コードを呼ぶ。
// @param tick この入力の tick 番号（絶対値）
// @return この tick に成立した発砲イベント
inline FireEvent WeaponStep(WeaponState& w, const SimInput& in, uint32_t tick)
{
    const WeaponDef& d = GetWeaponDef(w.weaponId);
    FireEvent ev{};

    // --- リロード完了処理 ---
    if (w.reloadEndTick != 0 && tick >= w.reloadEndTick)
    {
        int need = d.magSize - w.ammo;
        int take = (need < w.reserve) ? need : w.reserve;
        w.ammo += take;
        w.reserve -= take;
        w.reloadEndTick = 0;
    }

    bool reloading = (w.reloadEndTick != 0);

    // --- リロード開始（ボタンの立ち上がりのみ）---
    bool reloadBtn = (in.buttons & BTN_RELOAD) != 0;
    if (reloadBtn && !w.prevReload && !reloading
        && w.ammo < d.magSize && w.reserve > 0)
    {
        w.reloadEndTick = tick + d.reloadTicks;
        reloading = true;
    }
    w.prevReload = reloadBtn;

    // --- 発砲判定 ---
    bool shootBtn = (in.buttons & BTN_SHOOT) != 0;
    if (shootBtn && !reloading && w.ammo > 0 && tick >= w.nextFireTick)
    {
        ev.fired = true;
        ev.recoil = Recoil::Now(w.recoil, w.nextFireTick, tick);
        ev.dir = ShotDir(in.yaw, in.pitch, ev.recoil);
        w.ammo--;
        w.recoil = Recoil::Add(ev.recoil);
        w.nextFireTick = tick + d.fireInterval;
    }

    return ev;
}
