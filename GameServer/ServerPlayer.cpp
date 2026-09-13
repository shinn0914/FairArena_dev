/**
 * @file ServerPlayer.cpp
 * @brief ServerPlayer および AABB の実装。
 */
#include "ServerPlayer.h"
#include <algorithm>
#include <cmath>

bool AABB::Intersects(float ox, float oy, float oz,
    float dx, float dy, float dz,
    float maxDist) const
{
    float tmin = 0.0f;
    float tmax = maxDist;

    /**
     * @brief 1軸分のスラブ判定。tmin/tmax を絞り込む。
     * @return 軸上で交差している場合 true
     */
    auto check = [&](float o, float d, float bmin, float bmax) -> bool {
        if (std::abs(d) < 1e-6f)
            return (o >= bmin && o <= bmax);
        float t1 = (bmin - o) / d;
        float t2 = (bmax - o) / d;
        if (t1 > t2) std::swap(t1, t2);
        tmin = std::max(tmin, t1);
        tmax = std::min(tmax, t2);
        return tmin <= tmax;
        };

    return check(ox, dx, minX, maxX)
        && check(oy, dy, minY, maxY)
        && check(oz, dz, minZ, maxZ);
}

void ServerPlayer::UpdateColliders()
{
    // Swat.gltf の実測: Head ボーン(首の付け根) y=1.547 / 頭頂 y=1.854。
    // body は肩で切り、頭の横の空間を body 判定が拾わないようにする。
    bodyAabb = { x - 0.4f,  y,          z - 0.4f,
                 x + 0.4f,  y + 1.55f,  z + 0.4f };

    headAabb = { x - 0.22f, y + 1.55f,  z - 0.22f,
                 x + 0.22f, y + 1.85f,  z + 0.22f };
}

void ServerPlayer::SaveHistoryTick(uint32_t serverTick, const FxVec3& p)
{
    int i = serverTick & (HIST - 1);
    posHist[i] = p;
    histTick[i] = serverTick;
}

FxVec3 ServerPlayer::GetPositionAtTick(uint32_t serverTick) const
{
    int i = serverTick & (HIST - 1);
    if (histTick[i] == serverTick) return posHist[i];

    // 履歴に無い＝巻き戻しすぎ、またはまだ保存していない。
    // 以前はここで別 tick の記録を返しており、見当違いの場所で判定していた。
    // 一番新しい記録で代用する。
    uint32_t newest = 0;
    int best = i;
    for (int k = 0; k < HIST; ++k)
        if (histTick[k] > newest) { newest = histTick[k]; best = k; }
    return posHist[best];
}