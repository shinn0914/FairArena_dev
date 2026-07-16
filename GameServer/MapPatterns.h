#pragma once
#include <cstdint>
#include <vector>
#include "Packets.h"   // MapObstacle

inline const std::vector<MapObstacle>& GetMapPattern(uint8_t id)
{
    static const std::vector<MapObstacle> patterns[] = {
        /* 0 Open */ {},
        /* 1 Skirmish */ {
            { 0.0f, 0.5f, 0.0f,  3.0f, 1.5f, 0.6f },
            { 7.0f, 0.5f, 4.0f,  1.2f, 1.5f, 1.2f },
            {-7.0f, 0.5f, 4.0f,  1.2f, 1.5f, 1.2f },
            { 7.0f, 0.5f,-4.0f,  1.2f, 1.5f, 1.2f },
            {-7.0f, 0.5f,-4.0f,  1.2f, 1.5f, 1.2f },
        },
    };
    int n = (int)(sizeof(patterns) / sizeof(patterns[0]));
    return patterns[(id < n) ? id : 0];
}
inline uint8_t MapPatternCount() { return 2; }
