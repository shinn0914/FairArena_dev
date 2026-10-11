#pragma once
#include <cstdint>
#include "Sim/Fixed.h"

/**
 * @file FixedMath.h
 * @brief Deterministic integer math: sqrt, sin/cos (polynomial), 3D vector.
 */

 /// @brief Floor integer square root of a 64-bit value (bit-by-bit method).
inline uint32_t SqrtU64(uint64_t v)
{
    uint64_t rem = 0, root = 0;
    for (int i = 0; i < 32; ++i)
    {
        root <<= 1;
        rem = (rem << 2) | (v >> 62);
        v <<= 2;
        if (root < rem) { rem -= root + 1; root += 2; }
    }
    return (uint32_t)(root >> 1);
}

/// @brief sqrt for non-negative Fixed. Returns 0 for negative input.
inline Fixed FxSqrt(Fixed x)
{
    if (x.raw <= 0) return FX_ZERO;
    return Fixed::FromRaw((int32_t)SqrtU64((uint64_t)x.raw << 16));
}

/// @brief Angle unit: 0..65535 == one full turn (wraps naturally on overflow).
using Angle16 = uint16_t;

/// @brief One quarter turn in Angle16 units.
constexpr Angle16 ANGLE_QUARTER = 16384;

/**
 * @brief sin(pi/2 * t/65536) for t in [0,65536], result Q16.16 raw.
 *        5th-order polynomial, endpoint-exact (S(0)=0, S(65536)=65536).
 *        Max abs error ~0.1% (fine for movement/aim directions).
 */
inline int32_t SinQuarterQ16(int32_t t)
{
    // pi/2, -(pi/2)^3/6, adjusted 5th coef so that A+B+C == 65536 exactly.
    const int64_t A = 102944, B = -42334, C = 4926;
    int64_t u = ((int64_t)t * t) >> 16;      // t^2 in Q16
    int64_t p = B + ((u * C) >> 16);
    p = A + ((u * p) >> 16);
    return (int32_t)(((int64_t)t * p) >> 16);
}

/// @brief Deterministic sine of an Angle16.
inline Fixed FxSin(Angle16 a)
{
    uint32_t q = (a >> 14) & 3;              // quadrant 0..3
    int32_t  t = (int32_t)(a & 0x3FFF) << 2; // Q16 position inside quarter
    switch (q)
    {
    case 0:  return Fixed::FromRaw(SinQuarterQ16(t));
    case 1:  return Fixed::FromRaw(SinQuarterQ16(65536 - t));
    case 2:  return Fixed::FromRaw(-SinQuarterQ16(t));
    default: return Fixed::FromRaw(-SinQuarterQ16(65536 - t));
    }
}

/// @brief Deterministic cosine of an Angle16.
inline Fixed FxCos(Angle16 a)
{
    return FxSin((Angle16)(a + ANGLE_QUARTER));
}

/**
 * @struct FxVec3
 * @brief 3D vector of Fixed. Used by the deterministic movement sim.
 */
struct FxVec3
{
    Fixed x, y, z;

    FxVec3 operator+(const FxVec3& o) const { return { x + o.x, y + o.y, z + o.z }; }
    FxVec3 operator-(const FxVec3& o) const { return { x - o.x, y - o.y, z - o.z }; }
    FxVec3 operator*(Fixed s) const { return { x * s, y * s, z * s }; }
    FxVec3& operator+=(const FxVec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    bool operator==(const FxVec3& o) const { return x == o.x && y == o.y && z == o.z; }
};

/// @brief Squared length in raw^2 units (int64; exact, no overflow in map range).
inline int64_t LengthSq64(const FxVec3& v)
{
    return (int64_t)v.x.raw * v.x.raw
        + (int64_t)v.y.raw * v.y.raw
        + (int64_t)v.z.raw * v.z.raw;
}

/// @brief Length as Fixed. sqrt(sum of raw^2) is directly Q16.16 raw.
inline Fixed FxLength(const FxVec3& v)
{
    return Fixed::FromRaw((int32_t)SqrtU64((uint64_t)LengthSq64(v)));
}

/// @brief Normalize; returns zero vector if length is zero.
inline FxVec3 FxNormalize(const FxVec3& v)
{
    Fixed len = FxLength(v);
    if (len.raw == 0) return { FX_ZERO, FX_ZERO, FX_ZERO };
    return { v.x / len, v.y / len, v.z / len };
}