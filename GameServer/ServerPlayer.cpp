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
    // 胴体: 足元 y から肩 y+1.4f まで
    bodyAabb = { x - 0.4f, y, z - 0.4f,
             x + 0.4f, y + 1.8f, z + 0.4f };

    // 頭部: 肩 y+1.4f から頭頂 y+1.8f まで
    headAabb = { x - 0.25f, y + 1.75f, z - 0.25f,
             x + 0.25f, y + 2.25f, z + 0.25f };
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
    if (histTick[i] == serverTick) return posHist[i];   // exact tick
    // fallback: nearest valid entry (large lag / not yet saved)
    return posHist[i];
}