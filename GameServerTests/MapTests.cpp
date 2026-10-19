#include "MapPatterns.h"
#include "Sim/Hitbox.h"
#include "TestCheck.h"
#include <cmath>
#include <cstdio>

/**
 * @file MapTests.cpp
 * @brief マップの自己試験（step2c）。遊べるマップ × モードごとに、出現地点がアリーナの中にあり、
 *        障害物に重ならず、敵どうしの目線が出た瞬間に遮られていることを確かめる。
 *        Open（パターン0）は遮蔽の無い検証用なので、目線は調べない。
 */
namespace MapTest
{
    using Test::Result;
    using Test::Check;

    constexpr float FLOOR_Y = -1.0f;
    constexpr float EYE_Y = FLOOR_Y + 1.5f;   ///< 床に立つ人の目の高さ（MoveSim の EYE_HEIGHT）
    constexpr float ARENA = 19.0f;            ///< 外周の壁（MoveSim の wallMin/Max）
    constexpr float HALF_W = 0.25f;           ///< プレイヤーの当たりの箱の幅の半分（MoveSim の HALF_W）
    constexpr float HEIGHT = 1.0f;            ///< プレイヤーの当たりの箱の高さ（MoveSim の HEIGHT）

    /// @brief 障害物（Q16.16 の生の値）を float の箱にする
    Hitbox::Box ToBox(const MapObstacle& o)
    {
        const float s = 1.0f / 65536.0f;
        return { (o.cx - o.hx) * s, (o.cy - o.hy) * s, (o.cz - o.hz) * s,
                 (o.cx + o.hx) * s, (o.cy + o.hy) * s, (o.cz + o.hz) * s };
    }

    /// @brief 出現地点に立った人の箱が、障害物に重なるか（接しているだけなら重ならない）
    bool OverlapsObstacle(const MapDef& map, const SpawnPoint& sp)
    {
        for (const MapObstacle& o : map.obstacles)
        {
            const Hitbox::Box b = ToBox(o);
            if (sp.x - HALF_W < b.maxX && sp.x + HALF_W > b.minX
                && FLOOR_Y < b.maxY && FLOOR_Y + HEIGHT > b.minY
                && sp.z - HALF_W < b.maxZ && sp.z + HALF_W > b.minZ) return true;
        }
        return false;
    }

    /// @brief 2つの出現地点の目と目を結ぶ線が、どれかの障害物で遮られるか
    bool SightBlocked(const MapDef& map, const SpawnPoint& a, const SpawnPoint& b)
    {
        float dx = (float)(b.x - a.x), dz = (float)(b.z - a.z);
        float len = std::sqrt(dx * dx + dz * dz);
        if (len < 1e-3f) return false;
        dx /= len; dz /= len;
        for (const MapObstacle& o : map.obstacles)
            if (Hitbox::RayHitDist((float)a.x, EYE_Y, (float)a.z, dx, 0.0f, dz, len, ToBox(o)) >= 0.0f) return true;
        return false;
    }

    void TestMaps(Result& r)
    {
        static const char* const MODE_NAMES[] = { "duel", "team", "ffa" };
        char what[200];
        int playableMaps[3] = {};

        for (uint8_t id = 0; id < MapPatternCount(); ++id)
        {
            const MapDef& map = GetMap(id);
            std::snprintf(what, sizeof(what), "map %s: 障害物は %d 個まで（MapDataPacket に入る数）", map.name, MAX_OBSTACLES);
            Check(r, map.obstacles.size() <= (size_t)MAX_OBSTACLES, what);

            for (int mi = 0; mi < 3; ++mi)
            {
                const GameMode mode = (GameMode)mi;
                if (!MapSupports(id, mode)) continue;
                if (id != PATTERN_OPEN) playableMaps[mi]++;

                const int players = RuleOf(mode).players;
                for (int a = 0; a < players; ++a)
                {
                    const SpawnPoint& sa = MapSpawn(id, mode, a);
                    std::snprintf(what, sizeof(what), "map %s %s: 席%d の出現地点はアリーナの中", map.name, MODE_NAMES[mi], a);
                    Check(r, std::fabs((float)sa.x) + HALF_W <= ARENA && std::fabs((float)sa.z) + HALF_W <= ARENA, what);
                    std::snprintf(what, sizeof(what), "map %s %s: 席%d の出現地点は障害物に重ならない", map.name, MODE_NAMES[mi], a);
                    Check(r, !OverlapsObstacle(map, sa), what);

                    for (int b = a + 1; b < players; ++b)
                    {
                        const SpawnPoint& sb = MapSpawn(id, mode, b);
                        std::snprintf(what, sizeof(what), "map %s %s: 席%d と席%d の出現地点は別の場所", map.name, MODE_NAMES[mi], a, b);
                        Check(r, sa.x != sb.x || sa.z != sb.z, what);

                        // 敵どうし（チームが違う）だけ、出た瞬間の目線が遮られているかを見る
                        if (id == PATTERN_OPEN || TeamOf(mode, (uint8_t)a) == TeamOf(mode, (uint8_t)b)) continue;
                        std::snprintf(what, sizeof(what), "map %s %s: 席%d と席%d は出た瞬間に見えない", map.name, MODE_NAMES[mi], a, b);
                        Check(r, SightBlocked(map, sa, sb), what);
                    }
                }
            }
        }

        for (int mi = 0; mi < 3; ++mi)
        {
            std::snprintf(what, sizeof(what), "map: %s を遊べるマップが1つ以上ある（Open を除く）", MODE_NAMES[mi]);
            Check(r, playableMaps[mi] > 0, what);
        }
    }
}

/// @brief マップの自己試験を全部走らせる
void RunMapTests(Test::Result& r)
{
    MapTest::TestMaps(r);
}