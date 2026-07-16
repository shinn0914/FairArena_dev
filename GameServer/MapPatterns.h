#pragma once
#include <cstdint>
#include <vector>
#include "Packets.h"   // MapObstacle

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
    };
    int n = (int)(sizeof(patterns) / sizeof(patterns[0]));
    return patterns[(id < n) ? id : 0];
}
inline uint8_t MapPatternCount() { return 2; }
