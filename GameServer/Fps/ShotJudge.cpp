/**
 * @file ShotJudge.cpp
 * @brief 弾の当たり判定と、当たりの反映（step2b）。
 */
#include "ShotJudge.h"
#include "Sim/Hitbox.h"
#include <cmath>

ShotHit JudgeShot(const ShotRay& r, const ShotTarget* targets, int count,
    const std::vector<AABB>& walls)
{
    ShotHit best;
    for (int t = 0; t < count; ++t)
    {
        const ShotTarget& s = targets[t];
        if (!s.canBeHit) continue;   // 撃った本人・味方・倒れている人は、弾がすり抜ける

        // 頭を先に見る。頭に当たれば頭、外れたら胴
        float d = Hitbox::RayHitDist(r.ox, r.oy, r.oz, r.dx, r.dy, r.dz,
            Hitbox::SHOT_MAX_DIST, Hitbox::HeadBox(s.x, s.y, s.z));
        const bool head = (d >= 0.0f);
        if (!head)
            d = Hitbox::RayHitDist(r.ox, r.oy, r.oz, r.dx, r.dy, r.dz,
                Hitbox::SHOT_MAX_DIST, Hitbox::BodyBox(s.x, s.y, s.z));
        if (d < 0.0f) continue;

        // 遮蔽：当たっていても、相手の胴の高さまでの線の上に障害物があれば無効にする。
        // これが無いと壁越しに撃ち抜けてしまい、カバーが機能しない
        const float vx = s.x - r.ox;
        const float vy = s.y + Hitbox::COVER_AIM_HEIGHT - r.oy;
        const float vz = s.z - r.oz;
        const float distToTarget = std::sqrt(vx * vx + vy * vy + vz * vz);
        bool covered = false;
        for (const AABB& w : walls)
            if (w.Intersects(r.ox, r.oy, r.oz, r.dx, r.dy, r.dz, distToTarget)) { covered = true; break; }
        if (covered) continue;

        // いちばん手前の1人だけに当たる。手前の人に当たった弾は、後ろの人へは抜けない
        if (best.target < 0 || d < best.dist)
        {
            best.target = t;
            best.head = head;
            best.dist = d;
        }
    }
    return best;
}

int ApplyHits(LandedHit* hits, int hitCount, ServerPlayer* players, int playerCount)
{
    // HP は全部の弾の分を先に減らす。ここではまだ誰も倒さない
    for (int k = 0; k < hitCount; ++k)
    {
        ServerPlayer& p = players[hits[k].target];
        const int before = p.hp;
        p.hp -= hits[k].damage;
        if (p.hp < 0) p.hp = 0;
        hits[k].remainingHp = p.hp;
        hits[k].dealt = before - p.hp;                   // 成績のダメージ（B2d-1）
        hits[k].killed = before > 0 && p.hp == 0;        // キルはこの1発だけ（同じ tick に重ねて当たっても1回）
    }

    // HP が 0 になった人を、まとめて倒す
    int downed = 0;
    for (int i = 0; i < playerCount; ++i)
    {
        if (players[i].alive && players[i].hp == 0)
        {
            players[i].alive = false;
            ++downed;
        }
    }
    return downed;
}

double LimitDeclaredRewind(double declaredBack, double measuredBack, uint32_t queueWait, bool& clamped,
    RewindClamp* side)
{
    // 古い側を、以前は補間の遅れ 20 tick＋余裕 6 tick（433ms）まで許していた。
    // 補間のバッファは 100ms までになったので、古い申告で撃てる過去もそこまでに絞る。
    // 新しい側はサーバーの見積もりを基準にしない。EC2 では見積もりが実際より大きくなる場面があり
    // （1試合で 146発中 53発）、正しい申告を古い側へ切り詰めて幽霊ヒットを出していた
    const double lo = (double)queueWait;
    const double hi = measuredBack + (double)queueWait + (double)MAX_VIEW_BUFFER_TICKS + (double)VIEW_SLACK_TICKS;
    clamped = false;
    if (side) *side = RewindClamp::None;
    if (declaredBack < lo) { clamped = true; if (side) *side = RewindClamp::TooNew; return lo; }
    if (declaredBack > hi) { clamped = true; if (side) *side = RewindClamp::TooOld; return hi; }
    return declaredBack;
}