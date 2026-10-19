#pragma once
#include <cstdint>
#include <vector>
#include "Net/Packets.h"   // MapObstacle

// 障害物の形は Q16.16 の生の値（値 × 65536）。割り切れる値だけを使っているので、
// ここで丸めの差が生まれることはない。
//
// 床は y = -1。ジャンプは床から 1.10 の高さまで届く（速度は 60Hz で
// 11,10,...,1 と減るので 66/60）。そのため、使える高さは3段:
//
//   種類         上面 y  床からの高さ  cy       hy      どこから乗れるか
//   ------------------------------------------------------------------
//   段（step）   -0.25   0.75          -40960   24576   床から（0.35 余る）
//   台（ledge）   0.25   1.25          -24576   40960   段から（0.35 余る）。床からは乗れない
//   遮蔽（cover） 2.00   3.00           32768   98304   どこからも乗れない
//
// 目の高さは足元から 1.5 なので、台の上に立っていても「遮蔽」に完全に隠れる
// （目の y 1.75 に対して、上面は y 2.00）。
//
// パターンを足すときの決まり2つ:
//   - min.y は床と同じか、それより下にする。当たりの箱の高さは 1.0 だが、目は 1.5 に
//     あるので、プレイヤーが下をくぐれるものは、カメラが突き抜けてしまう。
//   - 段と、そこから乗る台は隣り合わせに置く。ジャンプで横に進めるのは 3.67 だけ
//     なので、接していない段どうしは登れない。

/// @brief パターン0には遮蔽がまったく無い。ネットコードの作業用に残している。
///        見通しが全部開いているので、遮蔽の判定を切り離して試せる。試合では選ばない。
inline constexpr uint8_t PATTERN_OPEN = 0;
/// @brief 通常の試合は、この番号から上のパターンから選ぶ。
inline constexpr uint8_t PATTERN_FIRST_PLAYABLE = 1;

/// @brief 出現地点。足元の (x, z) と、最初に向く方向（Angle16。0 が +Z、16384 が +X）。
///        向きはまだ使っていない。クライアントへ送るのは step4（今のクライアントは、
///        1対1 の出現地点 z=±15 を決め打ちしている。1対1 の値はそれと同じにしてある）
struct SpawnPoint { int x, z; uint16_t yaw; };

// モードごとの標準の出現地点（席の順）。チームは TeamOf（席 % チーム数）で決まる。
// 敵どうしの目線が出た瞬間に遮られていることは、自己試験（MapTests）で確かめる
/// @brief 1対1：中央の壁をはさんで向かい合う。席2と3は使わない
inline constexpr SpawnPoint SPAWN_DUEL[MAX_PLAYERS] = { { 0, -15, 0 }, { 0, 15, 32768 }, { 0, -15, 0 }, { 0, 15, 32768 } };
/// @brief 2対2：席0と2（チーム0）が z=-15、席1と3（チーム1）が z=+15。原点について点対称
inline constexpr SpawnPoint SPAWN_TEAM[MAX_PLAYERS] = { { -2, -15, 0 }, { 2, 15, 32768 }, { 2, -15, 0 }, { -2, 15, 32768 } };
/// @brief 4人戦：四隅から中央を向く
inline constexpr SpawnPoint SPAWN_FFA[MAX_PLAYERS] = { { -15, -15, 8192 }, { 15, 15, 40960 }, { 15, -15, 57344 }, { -15, 15, 24576 } };

/// @brief 1つのマップ：障害物、遊べるモード、モードごとの出現地点
struct MapDef
{
    const char* name;
    uint8_t     modeMask;                  ///< このマップで遊べるモード（1 << GameMode）
    std::vector<MapObstacle> obstacles;
    const SpawnPoint* spawns[3];           ///< モードごとの出現地点（席の順）。[GameMode] で引く
};

inline constexpr uint8_t MODE_BIT_DUEL = 1u << (unsigned)GameMode::Duel;
inline constexpr uint8_t MODE_BIT_TEAM = 1u << (unsigned)GameMode::Team;
inline constexpr uint8_t MODE_BIT_FFA = 1u << (unsigned)GameMode::FreeForAll;

inline const MapDef& GetMap(uint8_t id)
{
    static const std::vector<MapObstacle> skirmish = {
        //  cx      cy      cz       hx      hy     hz
        {      0, 32768,      0, 196608, 98304, 39322 }, // 中央の壁  c(0,0.5,0) h(3,1.5,0.6)
        { 458752, 32768, 262144,  78643, 98304, 78643 }, // c(7,0.5,4)   h(1.2,1.5,1.2)
        {-458752, 32768, 262144,  78643, 98304, 78643 },
        { 458752, 32768,-262144,  78643, 98304, 78643 },
        {-458752, 32768,-262144,  78643, 98304, 78643 },
    };
    static const std::vector<MapObstacle> ledge = {
        // 原点について回転対称なので、両方の出現地点から同じ配置が見える。
        // 左右の半分は、それぞれ違う形にしてある。
        //  cx        cy      cz        hx      hy     hz
        {       0,  32768,       0, 196608, 98304,  39322 }, // 中央の壁。出現地点どうしの見通しを切る
        {  327680, -40960,  393216, 131072, 24576, 131072 }, // 段  c(5,*,6)    h(2,*,2)     x 3〜7 を占める
        { -327680, -40960,  393216, 131072, 24576, 131072 },
        {  327680, -40960, -393216, 131072, 24576, 131072 },
        { -327680, -40960, -393216, 131072, 24576, 131072 },
        {  557056, -24576,  393216,  98304, 40960,  98304 }, // 台  c(8.5,*,6) h(1.5,*,1.5) x 7〜10 を占める
        { -557056, -24576,  393216,  98304, 40960,  98304 }, // x=7 の辺を段と共有する
        {  557056, -24576, -393216,  98304, 40960,  98304 },
        { -557056, -24576, -393216,  98304, 40960,  98304 },
        {  851968,  32768,       0,  39322, 98304, 196608 }, // 横の壁 c(13,0.5,0) h(0.6,1.5,3)
        { -851968,  32768,       0,  39322, 98304, 196608 },
    };
    // 4人戦用に足す壁。各辺の真ん中から外周の壁まで伸ばし、隣の隅どうしの見通しを切る（step2c）
    static const std::vector<MapObstacle> edgeWalls = {
        //  cx         cy      cz        hx      hy     hz
        {  1048576, 32768,        0, 196608, 98304,  32768 }, // c(16,0.5,0)  h(3,1.5,0.5)  x 13〜19
        { -1048576, 32768,        0, 196608, 98304,  32768 },
        {        0, 32768,  1048576,  32768, 98304, 196608 }, // c(0,0.5,16)  h(0.5,1.5,3)  z 13〜19
        {        0, 32768, -1048576,  32768, 98304, 196608 },
    };
    auto withEdges = [](std::vector<MapObstacle> base) {
        base.insert(base.end(), edgeWalls.begin(), edgeWalls.end());
        return base;};

    static const MapDef maps[] = {
        { "Open",      MODE_BIT_DUEL | MODE_BIT_TEAM | MODE_BIT_FFA, {},                  { SPAWN_DUEL, SPAWN_TEAM, SPAWN_FFA } },
        { "Skirmish",  MODE_BIT_DUEL | MODE_BIT_TEAM,                skirmish,            { SPAWN_DUEL, SPAWN_TEAM, SPAWN_FFA } },
        { "Ledge",     MODE_BIT_DUEL | MODE_BIT_TEAM,                ledge,               { SPAWN_DUEL, SPAWN_TEAM, SPAWN_FFA } },
        { "Skirmish4", MODE_BIT_FFA,                                 withEdges(skirmish), { SPAWN_DUEL, SPAWN_TEAM, SPAWN_FFA } },
        { "Ledge4",    MODE_BIT_FFA,                                 withEdges(ledge),    { SPAWN_DUEL, SPAWN_TEAM, SPAWN_FFA } },
    };
    const int n = (int)(sizeof(maps) / sizeof(maps[0]));
    return maps[(id < n) ? id : 0];
}

/// @brief マップの障害物
inline const std::vector<MapObstacle>& GetMapPattern(uint8_t id) { return GetMap(id).obstacles; }
inline uint8_t MapPatternCount() { return 5; }

/// @brief そのマップで、そのモードを遊べるか
inline bool MapSupports(uint8_t id, GameMode m)
{
    return id < MapPatternCount() && (GetMap(id).modeMask & (1u << (unsigned)m)) != 0;
}

/// @brief マップ × モード × 席の出現地点
inline const SpawnPoint& MapSpawn(uint8_t id, GameMode m, int slot)
{
    const unsigned mi = ((unsigned)m < 3) ? (unsigned)m : 0;
    return GetMap(id).spawns[mi][(slot >= 0 && slot < MAX_PLAYERS) ? slot : 0];
}
