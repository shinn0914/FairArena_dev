#pragma once
#include <cstdio>

/**
 * @file TestCheck.h
 * @brief 自己試験の小さな道具。通らなかった項目だけを NG として出し、数を数える。
 */
namespace Test
{
    /// @brief 通った数と通らなかった数
    struct Result { int pass = 0; int fail = 0; };

    /// @brief ok でなければ NG として what を出す
    inline void Check(Result& r, bool ok, const char* what)
    {
        if (ok) { ++r.pass; return; }
        ++r.fail;
        std::printf("[Test] NG: %s\n", what);
    }
}
