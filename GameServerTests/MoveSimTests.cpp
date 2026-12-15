#include "Sim/MoveSim.h"
#include "Sim/NetRand.h"
#include "Sim/WeaponSim.h"
#include "TestCheck.h"

/**
 * @file MoveSimTests.cpp
 * @brief 撃ち合いの手触り（版8）の自己試験。最高速から止まるまでの tick 数、倒すのに要る弾の数、
 *        リコイルの進みと戻り、ばらつきの広さを確かめる。
 *        数字を変えたときに、止まって撃つ意味が無くなっていないかに気づくため。
 */
namespace MoveSimTest
{
    using Test::Result;
    using Test::Check;

    /// @brief 同じボタンを ticks の間押し続ける
    void Hold(SimState& s, uint8_t buttons, int ticks, const SimWorld& w)
    {
        SimInput in{};   // 向きは 0（+Z）なので、右は +X
        in.buttons = buttons;
        for (int i = 0; i < ticks; ++i) SimStep(s, in, w);
    }

    /// @brief 地面で、右へ最高速で走っている状態
    SimState Running(const SimWorld& w)
    {
        SimState s{};
        s.pos = { Fixed::FromInt(-12), Fixed::FromInt(-1), FX_ZERO };
        s.onGround = true;
        Hold(s, BTN_RIGHT, 30, w);
        return s;
    }

    /// @brief 右へ動く速さが、まっすぐ撃てる速さ（左右どちらの向きでも）か
    bool Steady(const SimState& s)
    {
        const Fixed v = s.vel.x < FX_ZERO ? -s.vel.x : s.vel.x;
        return v < SimConst::ACCURATE_SPEED;
    }

    /// @brief そのボタンを押し続けて、まっすぐ撃てる速さに落ちるまでの tick 数
    int TicksToSteady(SimState s, uint8_t buttons, const SimWorld& w)
    {
        for (int t = 1; t <= 60; ++t)
        {
            Hold(s, buttons, 1, w);
            if (Steady(s)) return t;
        }
        return 999;
    }

    void RunMove(Result& r)
    {
        const SimWorld w;
        const SimState run = Running(w);
        Check(r, run.vel.x > Fixed::FromRatio(99, 10) && run.vel.x <= SimConst::MOVESPEED, "版8: 走ると最高速の 10 に届く");

        const int release = TicksToSteady(run, 0, w);
        const int counter = TicksToSteady(run, BTN_LEFT, w);
        Check(r, release >= 8 && release <= 10, "版8: 離すと約 150ms で、まっすぐ撃てる速さになる");
        Check(r, counter >= 2 && counter <= 3, "版8: 反対のキーなら 50ms までに、まっすぐ撃てる速さになる");

        SimState c = run;
        Hold(c, BTN_LEFT, counter, w);
        Hold(c, BTN_LEFT, 1, w);
        Check(r, Steady(c), "版8: 反対のキーを 1 tick 長く押しても、まだまっすぐ撃てる");
        Hold(c, BTN_LEFT, 10, w);
        Check(r, !Steady(c), "版8: 反対のキーを押し続けると、逆へ走り出す");

        SimState stop = run;
        Hold(stop, 0, 20, w);
        Check(r, stop.vel.x.raw == 0 && stop.vel.z.raw == 0, "版8: 離して 20 tick で、完全に止まる");
        const Fixed x = stop.pos.x;
        Hold(stop, 0, 60, w);
        Check(r, stop.pos.x == x, "版8: 止まった後は、少しも動かない");
    }

    /// @brief 引き金を every tick ごとに1回引いて shots 発撃ち、最後の弾のリコイルの進みを返す
    int RecoilAfter(int shots, uint32_t every)
    {
        WeaponState w{};
        SimInput in{};
        int last = 0;
        uint32_t tick = 1;
        for (int n = 0; n < shots; )
        {
            in.buttons = ((tick - 1) % every == 0) ? BTN_SHOOT : 0;
            const FireEvent ev = WeaponStep(w, in, tick++);
            if (ev.fired) { last = ev.recoil; ++n; }
        }
        return last;
    }

    void RunRecoil(Result& r)
    {
        Check(r, RecoilAfter(1, 6) == 0 && Recoil::At(0).yaw == 0 && Recoil::At(0).pitch == 0, "版8: 1発目は狙ったところへ飛ぶ");
        Check(r, RecoilAfter(10, 6) == 9 * Recoil::UNIT, "版8: 撃ち続けると、1発ごとに形が進む");
        Check(r, RecoilAfter(30, 6) == 29 * Recoil::UNIT, "版8: マガジンの最後の弾まで形がある");
        Check(r, RecoilAfter(10, 12) == 0, "版8: 0.2秒ずつ空けた単発は、ずれない");

        const uint8_t full = Recoil::Add(29 * Recoil::UNIT);
        Check(r, full == 240 && Recoil::Add(full) == 240, "版8: 進みは 240 で止まる（配信の 1＋進み が 1 バイトに入る）");
        bool falls = true;
        for (uint32_t t = 0; t < Recoil::RESET_TICKS; ++t)
        {
            const uint8_t now = Recoil::Now(full, 100, 100 + t), next = Recoil::Now(full, 100, 101 + t);
            if (next >= now && now != 0) falls = false;
        }
        Check(r, falls && Recoil::Now(full, 100, 100 + Recoil::RESET_TICKS) == 0, "版8: 撃つのをやめると戻り続け、0.3秒で元に戻る");

        const FxVec3 up = ShotDir(0, (Angle16)16300, full);
        Check(r, up.z >= FX_ZERO, "版8: 真上の近くで撃っても、弾が後ろへ飛ばない");
    }

    void RunSpread(Result& r)
    {
        const SimWorld w;
        SimState s = Running(w);
        Check(r, Spread::Angle(s) > Spread::RUN * 9 / 10 && Spread::Angle(s) <= Spread::RUN, "版8: 走りながら撃つと、約 7° までばらつく");
        Hold(s, BTN_LEFT, 2, w);
        Check(r, Spread::Angle(s) == 0, "版8: 逆キーで止まれば、ばらつかない");
        Hold(s, BTN_JUMP, 2, w);
        Check(r, Spread::Angle(s) == Spread::AIR, "版8: 跳んでいる間は、いちばんばらつく");

        // 円の中に収まり、四方へ片寄らない
        NetRand rng(7);
        int64_t sumYaw = 0, sumPitch = 0;
        bool inside = true;
        const int N = 20000;
        for (int i = 0; i < N; ++i)
        {
            const uint32_t r1 = rng.NextU32(), r2 = rng.NextU32();
            const AimOffset o = Spread::Roll(Spread::RUN, r1, r2);
            sumYaw += o.yaw;
            sumPitch += o.pitch;
            if ((int64_t)o.yaw * o.yaw + (int64_t)o.pitch * o.pitch > (int64_t)(Spread::RUN + 2) * (Spread::RUN + 2)) inside = false;
        }
        Check(r, inside, "版8: ばらつきは、決めた広さの外へ出ない");
        Check(r, sumYaw / N < 20 && sumYaw / N > -20 && sumPitch / N < 20 && sumPitch / N > -20, "版8: ばらつきは、どちらにも片寄らない");
    }

    void RunDamage(Result& r)
    {
        const WeaponDef& d = GetWeaponDef(0);
        Check(r, d.bodyDamage * 3 < 100 && d.bodyDamage * 4 >= 100, "版8: 胴は4発で倒れる");
        Check(r, d.headDamage < 100 && d.headDamage * 2 >= 100, "版8: 頭は2発で倒れる（1発では倒れない）");
        Check(r, d.headDamage + d.bodyDamage >= 100, "版8: 頭1発と胴1発で倒れる");
    }
}

void RunMoveSimTests(Test::Result& r)
{
    MoveSimTest::RunMove(r);
    MoveSimTest::RunDamage(r);
    MoveSimTest::RunRecoil(r);
    MoveSimTest::RunSpread(r);
}