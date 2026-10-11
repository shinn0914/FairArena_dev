#pragma once
#include <cstdint>
#include <vector>
#include "Net/Packets.h"   // MapObstacle

// Obstacle geometry is Q16.16 raw (value * 65536). Only values that divide
// exactly are used, so nothing here introduces a rounding difference.
//
// The floor is y = -1 and a jump reaches 1.10 above it (velocity runs
// 11,10,...,1 at 60 Hz, so 66/60). That gives three usable tiers:
//
//   tier     top y   above floor   cy       hy      mountable from
//   ------------------------------------------------------------------
//   step     -0.25   0.75          -40960   24576   the ground (0.35 spare)
//   ledge     0.25   1.25          -24576   40960   a step (0.35 spare), never the ground
//   cover     2.00   3.00           32768   98304   nowhere
//
// Eye level is 1.5 above the feet, so "cover" hides a player completely even
// when they stand on a ledge: eye y 1.75 against a top of y 2.00.
//
// Two rules when adding a pattern:
//   - keep min.y at or below the floor. The collision box is 1.0 tall but the
//     eye sits at 1.5, so anything a player can walk under lets the camera
//     pass straight through it.
//   - put a step and the ledge it feeds next to each other. A jump only
//     carries 3.67 horizontally, so tiers that do not touch cannot be climbed.

/// @brief Pattern 0 has no cover at all. Kept for netcode work, where every
///        sight line being open isolates the occlusion tests. Never played.
inline constexpr uint8_t PATTERN_OPEN = 0;
/// @brief Normal matches draw from this index upwards.
inline constexpr uint8_t PATTERN_FIRST_PLAYABLE = 1;

inline const std::vector<MapObstacle>& GetMapPattern(uint8_t id)
{
    static const std::vector<MapObstacle> patterns[] = {
        /* 0 Open */ {},
        /* 1 Skirmish */ {
            //  cx      cy      cz       hx      hy     hz
            {      0, 32768,      0, 196608, 98304, 39322 }, // center wall  c(0,0.5,0) h(3,1.5,0.6)
            { 458752, 32768, 262144,  78643, 98304, 78643 }, // c(7,0.5,4)   h(1.2,1.5,1.2)
            {-458752, 32768, 262144,  78643, 98304, 78643 },
            { 458752, 32768,-262144,  78643, 98304, 78643 },
            {-458752, 32768,-262144,  78643, 98304, 78643 },
        },
        /* 2 Ledge */ {
            // Rotationally symmetric about the origin, so both spawns face the
            // same layout while the left and right halves differ from each other.
            //  cx        cy      cz        hx      hy     hz
            {       0,  32768,       0, 196608, 98304,  39322 }, // center wall, breaks the spawn sight line
            {  327680, -40960,  393216, 131072, 24576, 131072 }, // step  c(5,*,6)    h(2,*,2)     spans x 3..7
            { -327680, -40960,  393216, 131072, 24576, 131072 },
            {  327680, -40960, -393216, 131072, 24576, 131072 },
            { -327680, -40960, -393216, 131072, 24576, 131072 },
            {  557056, -24576,  393216,  98304, 40960,  98304 }, // ledge c(8.5,*,6) h(1.5,*,1.5) spans x 7..10
            { -557056, -24576,  393216,  98304, 40960,  98304 }, // shares the x=7 edge with the step
            {  557056, -24576, -393216,  98304, 40960,  98304 },
            { -557056, -24576, -393216,  98304, 40960,  98304 },
            {  851968,  32768,       0,  39322, 98304, 196608 }, // side wall c(13,0.5,0) h(0.6,1.5,3)
            { -851968,  32768,       0,  39322, 98304, 196608 },
        },
    };
    int n = (int)(sizeof(patterns) / sizeof(patterns[0]));
    return patterns[(id < n) ? id : 0];
}
inline uint8_t MapPatternCount() { return 3; }
