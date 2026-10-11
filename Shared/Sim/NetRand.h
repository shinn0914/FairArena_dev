#pragma once
#include <cstdint>

/**
 * @struct NetRand
 * @brief Deterministic PRNG (xorshift32). Same seed => same stream on
 *        both client and server. Reserved for future recoil/spread.
 */
struct NetRand
{
    uint32_t state;

    explicit NetRand(uint32_t seed = 1u) : state(seed ? seed : 1u) {}

    /// @brief Next 32-bit value.
    uint32_t NextU32()
    {
        uint32_t x = state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state = x;
        return x;
    }

    /// @brief Uniform value in [0, n). n must be > 0.
    uint32_t NextRange(uint32_t n) { return NextU32() % n; }
};