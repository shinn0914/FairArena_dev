#pragma once
#include <cstdint>

/**
 * @struct NetRand
 * @brief 決定論の疑似乱数（xorshift32）。同じ種なら、クライアントでもサーバーでも
 *        同じ並びが出る。決定論の自己確認で使う。弾のばらつきには使わない
 *        （並びを先読みできるので、サーバーが libsodium の乱数で決める）。
 */
struct NetRand
{
    uint32_t state;

    explicit NetRand(uint32_t seed = 1u) : state(seed ? seed : 1u) {}

    /// @brief 次の 32bit の値。
    uint32_t NextU32()
    {
        uint32_t x = state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state = x;
        return x;
    }

    /// @brief [0, n) の一様な値。n は 0 より大きいこと。
    uint32_t NextRange(uint32_t n) { return NextU32() % n; }
};