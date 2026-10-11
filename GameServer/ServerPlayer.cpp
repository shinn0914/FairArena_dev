/**
 * @file ServerPlayer.cpp
 * @brief ServerPlayer および AABB の実装。
 */
#include "ServerPlayer.h"
#include "Sim/Hitbox.h"
#include <algorithm>
#include <cmath>

bool AABB::Intersects(float ox, float oy, float oz,
    float dx, float dy, float dz,
    float maxDist) const
{
    // 判定の計算は Hitbox.h に1つだけ置き、クライアントの命中予測と同じ関数を呼ぶ
    return Hitbox::RayHitsBox(ox, oy, oz, dx, dy, dz, maxDist,
        Hitbox::Box{ minX, minY, minZ, maxX, maxY, maxZ });
}

void ServerPlayer::UpdateColliders()
{
    // 寸法も箱の作り方も Hitbox.h にだけ書く。クライアントの命中予測と
    // 少しでも違うと予測が外れる
    const Hitbox::Box b = Hitbox::BodyBox(x, y, z);
    const Hitbox::Box h = Hitbox::HeadBox(x, y, z);
    bodyAabb = { b.minX, b.minY, b.minZ, b.maxX, b.maxY, b.maxZ };
    headAabb = { h.minX, h.minY, h.minZ, h.maxX, h.maxY, h.maxZ };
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