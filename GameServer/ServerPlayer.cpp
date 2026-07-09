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

void ServerPlayer::SaveHistory(double serverTimeMs)
{
    PositionSnapshot snap{};
    snap.x = this->x;
    snap.y = this->y;
    snap.z = this->z;
    snap.serverTimeMs = serverTimeMs;
    history[historyHead] = snap;
    historyHead = (historyHead + 1) % HISTORY_SIZE;
    if (historyCount < HISTORY_SIZE) historyCount++;
}

PositionSnapshot ServerPlayer::GetPositionAt(double serverTimeMs) const
{
    if (historyCount == 0)
    {
        PositionSnapshot s{};
        s.x = x; s.y = y; s.z = z; s.serverTimeMs = serverTimeMs;
        return s;
    }

    int oldestIdx = (historyHead - historyCount + HISTORY_SIZE) % HISTORY_SIZE;
    int newestIdx = (historyHead - 1 + HISTORY_SIZE) % HISTORY_SIZE;

    // 範囲外はクランプ
    if (serverTimeMs <= history[oldestIdx].serverTimeMs) return history[oldestIdx];
    if (serverTimeMs >= history[newestIdx].serverTimeMs) return history[newestIdx];

    // 前後2点を探して線形補間
    for (int i = 0; i < historyCount - 1; ++i)
    {
        int a = (oldestIdx + i) % HISTORY_SIZE;
        int b = (oldestIdx + i + 1) % HISTORY_SIZE;
        double ta = history[a].serverTimeMs;
        double tb = history[b].serverTimeMs;
        if (serverTimeMs >= ta && serverTimeMs <= tb)
        {
            double span = tb - ta;
            float t = (span > 1e-6) ? (float)((serverTimeMs - ta) / span) : 0.0f;
            PositionSnapshot s{};
            s.x = history[a].x + (history[b].x - history[a].x) * t;
            s.y = history[a].y + (history[b].y - history[a].y) * t;
            s.z = history[a].z + (history[b].z - history[a].z) * t;
            s.serverTimeMs = serverTimeMs;
            return s;
        }
    }
    return history[newestIdx];
}


