#pragma once
#include <cstdint>

/**
 * @struct Fixed
 * @brief Q16.16 fixed-point scalar. Integer math only, so results are
 *        bit-identical across MSVC(Windows) and g++(Linux).
 * @note  Comments in SharedSim files are ASCII-only on purpose
 *        (avoids Shift-JIS 0x5C issues on the server compiler).
 */
struct Fixed
{
    int32_t raw = 0;

    static constexpr int     FRAC_BITS = 16;
    static constexpr int32_t ONE_RAW = 1 << FRAC_BITS;

    /// @brief Build from raw Q16.16 bits.
    static constexpr Fixed FromRaw(int32_t r) { Fixed f; f.raw = r; return f; }
    /// @brief Build from an integer.
    static constexpr Fixed FromInt(int32_t v) { return FromRaw(v << FRAC_BITS); }
    /// @brief Build from a ratio num/den (compile-time friendly constants).
    static constexpr Fixed FromRatio(int32_t num, int32_t den)
    {
        return FromRaw((int32_t)(((int64_t)num << FRAC_BITS) / den));
    }

    /// @brief Truncate toward negative infinity to integer part.
    constexpr int32_t ToInt() const { return raw >> FRAC_BITS; }
    /// @brief Display/debug only. NEVER feed the result back into the sim.
    float ToFloat() const { return (float)raw / (float)ONE_RAW; }

    constexpr Fixed operator-() const { return FromRaw(-raw); }
    constexpr Fixed operator+(Fixed o) const { return FromRaw(raw + o.raw); }
    constexpr Fixed operator-(Fixed o) const { return FromRaw(raw - o.raw); }
    /// @brief Multiply via 64-bit intermediate (no overflow for game ranges).
    constexpr Fixed operator*(Fixed o) const
    {
        return FromRaw((int32_t)(((int64_t)raw * o.raw) >> FRAC_BITS));
    }
    /// @brief Divide via 64-bit intermediate. Caller must ensure o != 0.
    constexpr Fixed operator/(Fixed o) const
    {
        return FromRaw((int32_t)(((int64_t)raw << FRAC_BITS) / o.raw));
    }

    Fixed& operator+=(Fixed o) { raw += o.raw; return *this; }
    Fixed& operator-=(Fixed o) { raw -= o.raw; return *this; }
    Fixed& operator*=(Fixed o) { *this = *this * o; return *this; }
    Fixed& operator/=(Fixed o) { *this = *this / o; return *this; }

    constexpr bool operator==(Fixed o) const { return raw == o.raw; }
    constexpr bool operator!=(Fixed o) const { return raw != o.raw; }
    constexpr bool operator< (Fixed o) const { return raw < o.raw; }
    constexpr bool operator<=(Fixed o) const { return raw <= o.raw; }
    constexpr bool operator> (Fixed o) const { return raw > o.raw; }
    constexpr bool operator>=(Fixed o) const { return raw >= o.raw; }
};

/// @brief Common constants.
constexpr Fixed FX_ZERO = Fixed::FromRaw(0);
constexpr Fixed FX_ONE = Fixed::FromInt(1);
constexpr Fixed FX_HALF = Fixed::FromRatio(1, 2);