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

void ServerPlayer::SaveHistory(uint32_t timestamp)
{
    PositionSnapshot snap{};
    snap.x = this->x;
    snap.y = this->y;
    snap.z = this->z;
    snap.timestamp = timestamp;
    history[historyHead] = snap;
    historyHead = (historyHead + 1) % HISTORY_SIZE;
    if (historyCount < HISTORY_SIZE) historyCount++;
}

PositionSnapshot ServerPlayer::GetPositionAt(uint32_t timestamp) const
{
    if (historyCount == 0)
    {
        PositionSnapshot snap{};
        snap.x = this->x;
        snap.y = this->y;
        snap.z = this->z;
        snap.timestamp = timestamp;
        return snap;
    }

    int best = historyHead - 1;
    if (best < 0) best += HISTORY_SIZE;

    uint32_t bestDiff = UINT32_MAX;
    for (int i = 0; i < historyCount; i++)
    {
        int idx = (historyHead - 1 - i + HISTORY_SIZE) % HISTORY_SIZE;
        uint32_t diff = (timestamp > history[idx].timestamp)
            ? timestamp - history[idx].timestamp
            : history[idx].timestamp - timestamp;
        if (diff < bestDiff)
        {
            bestDiff = diff;
            best = idx;
        }
    }
    return history[best];
}
