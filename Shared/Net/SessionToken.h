#pragma once
#include <cstdint>
#include <cstddef>
#include <string>

/**
 * @file SessionToken.h
 * @brief セッショントークン（試合の席の鍵）。H で 64bit から 256bit にした（通信の版4）。
 *        作るのはマッチメイカーだけで、OS の暗号用の乱数で埋める（MatchMakingServer.cpp）。
 *        ロビー・クライアント・ゲームサーバーは受け取って渡す・比べるだけ。
 */

 /// @brief トークンの大きさ（バイト）
static constexpr size_t SESSION_TOKEN_BYTES = 32;

/// @brief 2つのトークンが同じか。中身によって時間が変わらないよう、途中で抜けずに全部比べる
inline bool SessionTokenEquals(const uint8_t* a, const uint8_t* b)
{
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < SESSION_TOKEN_BYTES; ++i) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

/// @brief 16進64文字にする（session.txt に書くため）
inline std::string SessionTokenToHex(const uint8_t* token)
{
    static const char digits[] = "0123456789abcdef";
    std::string s;
    s.reserve(SESSION_TOKEN_BYTES * 2);
    for (size_t i = 0; i < SESSION_TOKEN_BYTES; ++i)
    {
        s += digits[token[i] >> 4];
        s += digits[token[i] & 0x0F];
    }
    return s;
}

/// @brief 16進64文字から戻す。長さか文字が違えば false（版3までの10進の session.txt など）
inline bool SessionTokenFromHex(const std::string& hex, uint8_t* out)
{
    if (hex.size() != SESSION_TOKEN_BYTES * 2) return false;
    auto nibble = [](char c) -> int
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
    for (size_t i = 0; i < SESSION_TOKEN_BYTES; ++i)
    {
        int hi = nibble(hex[i * 2]);
        int lo = nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)(hi * 16 + lo);
    }
    return true;
}