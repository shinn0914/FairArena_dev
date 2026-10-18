#pragma once
#include <cstdint>
#include "Sim/Fixed.h"

/**
 * @file FixedMath.h
 * @brief 決定論の整数の計算：平方根、sin/cos（多項式）、3次元ベクトル。
 */

 /// @brief 64bit の値の整数平方根（切り捨て。1ビットずつ求める方法）。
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

/// @brief 0 以上の Fixed の平方根。負の値には 0 を返す。
inline Fixed FxSqrt(Fixed x)
{
    if (x.raw <= 0) return FX_ZERO;
    return Fixed::FromRaw((int32_t)SqrtU64((uint64_t)x.raw << 16));
}

/// @brief 角度の単位：0〜65535 で1回転（あふれると自然に一周する）。
using Angle16 = uint16_t;

/// @brief Angle16 での4分の1回転。
constexpr Angle16 ANGLE_QUARTER = 16384;

/**
 * @brief t が [0,65536] のときの sin(pi/2 * t/65536)。結果は Q16.16 の生の値。
 *        5次の多項式で、両端はぴったり合う（S(0)=0, S(65536)=65536）。
 *        誤差の絶対値は最大で約0.1%（移動と狙いの向きには十分）。
 */
inline int32_t SinQuarterQ16(int32_t t)
{
    // pi/2、-(pi/2)^3/6、それに A+B+C がぴったり 65536 になるよう調整した5次の係数。
    const int64_t A = 102944, B = -42334, C = 4926;
    int64_t u = ((int64_t)t * t) >> 16;      // Q16 での t^2
    int64_t p = B + ((u * C) >> 16);
    p = A + ((u * p) >> 16);
    return (int32_t)(((int64_t)t * p) >> 16);
}

/// @brief Angle16 の決定論の sin。
inline Fixed FxSin(Angle16 a)
{
    uint32_t q = (a >> 14) & 3;              // 象限 0〜3
    int32_t  t = (int32_t)(a & 0x3FFF) << 2; // 4分の1回転の中での位置（Q16）
    switch (q)
    {
    case 0:  return Fixed::FromRaw(SinQuarterQ16(t));
    case 1:  return Fixed::FromRaw(SinQuarterQ16(65536 - t));
    case 2:  return Fixed::FromRaw(-SinQuarterQ16(t));
    default: return Fixed::FromRaw(-SinQuarterQ16(65536 - t));
    }
}

/// @brief Angle16 の決定論の cos。
inline Fixed FxCos(Angle16 a)
{
    return FxSin((Angle16)(a + ANGLE_QUARTER));
}

/**
 * @struct FxVec3
 * @brief Fixed の3次元ベクトル。決定論の移動シムで使う。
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

/// @brief 長さの2乗。単位は生の値の2乗（int64。正確で、マップの範囲ではあふれない）。
inline int64_t LengthSq64(const FxVec3& v)
{
    return (int64_t)v.x.raw * v.x.raw
        + (int64_t)v.y.raw * v.y.raw
        + (int64_t)v.z.raw * v.z.raw;
}

/// @brief 長さを Fixed で返す。生の値の2乗の和の平方根が、そのまま Q16.16 の生の値になる。
inline Fixed FxLength(const FxVec3& v)
{
    return Fixed::FromRaw((int32_t)SqrtU64((uint64_t)LengthSq64(v)));
}

/// @brief 長さを1にする。長さが 0 なら 0 のベクトルを返す。
inline FxVec3 FxNormalize(const FxVec3& v)
{
    Fixed len = FxLength(v);
    if (len.raw == 0) return { FX_ZERO, FX_ZERO, FX_ZERO };
    return { v.x / len, v.y / len, v.z / len };
}