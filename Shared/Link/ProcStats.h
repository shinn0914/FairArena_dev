#pragma once
/**
 * @file ProcStats.h
 * @brief 自分のプロセスの CPU 時間と実メモリを読む（管理ページのサービスごとの数字）。ヘッダーだけ。
 *        Linux は getrusage と /proc/self/statm、Windows は GetProcessTimes と GetProcessMemoryInfo。
 */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#include <cstdio>
#endif
#include <cstdint>

namespace ProcStats
{
    struct Sample
    {
        uint64_t cpuUs = 0;      ///< 起動してからの CPU 時間（利用者＋OS、マイクロ秒）
        uint64_t rssBytes = 0;   ///< 使っている実メモリ
    };

    inline Sample Read()
    {
        Sample s;
#ifdef _WIN32
        FILETIME created, exited, kernel, user;
        if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        {
            auto ticks = [](const FILETIME& f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; };
            s.cpuUs = (ticks(kernel) + ticks(user)) / 10;   // 100ns 単位 → マイクロ秒
        }
        PROCESS_MEMORY_COUNTERS pmc{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
            s.rssBytes = pmc.WorkingSetSize;
#else
        rusage ru{};
        if (getrusage(RUSAGE_SELF, &ru) == 0)
        {
            s.cpuUs = (uint64_t)ru.ru_utime.tv_sec * 1000000 + ru.ru_utime.tv_usec
                + (uint64_t)ru.ru_stime.tv_sec * 1000000 + ru.ru_stime.tv_usec;
        }
        // 2つ目の数が、実メモリにあるページの数
        if (FILE* f = std::fopen("/proc/self/statm", "r"))
        {
            unsigned long long total = 0, resident = 0;
            if (std::fscanf(f, "%llu %llu", &total, &resident) == 2)
                s.rssBytes = resident * (uint64_t)sysconf(_SC_PAGESIZE);
            std::fclose(f);
        }
#endif
        return s;
    }
}
