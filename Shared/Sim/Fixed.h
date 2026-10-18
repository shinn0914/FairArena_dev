#pragma once
#include <cstdint>

/**
 * @struct Fixed
 * @brief Q16.16 の固定小数点数。整数の計算だけを使うので、MSVC（Windows）と
 *        g++（Linux）で結果がビット単位で一致する。
 */
struct Fixed
{
    int32_t raw = 0;

    static constexpr int     FRAC_BITS = 16;
    static constexpr int32_t ONE_RAW = 1 << FRAC_BITS;

    /// @brief Q16.16 の生のビットから作る。
    static constexpr Fixed FromRaw(int32_t r) { Fixed f; f.raw = r; return f; }
    /// @brief 整数から作る。
    static constexpr Fixed FromInt(int32_t v) { return FromRaw(v * ONE_RAW); }
    /// @brief 分数 num/den から作る（コンパイル時の定数に向く）。
    static constexpr Fixed FromRatio(int32_t num, int32_t den)
    {
        return FromRaw((int32_t)(((int64_t)num * ONE_RAW) / den));
    }

    /// @brief 負の無限大の方向へ切り捨てて、整数部を取る。
    constexpr int32_t ToInt() const { return raw >> FRAC_BITS; }
    /// @brief 表示とデバッグ専用。結果を絶対にシムへ戻さないこと。
    float ToFloat() const { return (float)raw / (float)ONE_RAW; }

    constexpr Fixed operator-() const { return FromRaw(-raw); }
    constexpr Fixed operator+(Fixed o) const { return FromRaw(raw + o.raw); }
    constexpr Fixed operator-(Fixed o) const { return FromRaw(raw - o.raw); }
    /// @brief 途中を 64bit にして掛ける（ゲームで使う範囲ではあふれない）。
    constexpr Fixed operator*(Fixed o) const
    {
        return FromRaw((int32_t)(((int64_t)raw * o.raw) >> FRAC_BITS));
    }
    /// @brief 途中を 64bit にして割る。o が 0 でないことは呼ぶ側が保証する。
    constexpr Fixed operator/(Fixed o) const
    {
        return FromRaw((int32_t)(((int64_t)raw * ONE_RAW) / o.raw));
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

/// @brief よく使う定数。
constexpr Fixed FX_ZERO = Fixed::FromRaw(0);
constexpr Fixed FX_ONE = Fixed::FromInt(1);
constexpr Fixed FX_HALF = Fixed::FromRatio(1, 2);