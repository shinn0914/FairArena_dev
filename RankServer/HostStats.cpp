/**
 * @file HostStats.cpp
 * @brief 機械の数字を読む。
 */
#include "HostStats.h"
#include <chrono>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/statvfs.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#endif

namespace
{
    constexpr double MB = 1024.0 * 1024.0;

    int64_t SteadyMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

#ifndef _WIN32
    /// @brief /proc/meminfo の1行（kB）
    uint64_t MemInfoKb(const std::string& text, const char* key)
    {
        const size_t p = text.find(key);
        if (p == std::string::npos) return 0;
        return std::strtoull(text.c_str() + p + std::strlen(key), nullptr, 10);
    }
#endif
}

float HostStats::Percent(const CpuTicks& now, const CpuTicks& prev, float* stealPct)
{
    if (now.total <= prev.total) { if (stealPct) *stealPct = 0.0f; return 0.0f; }
    const double dt = (double)(now.total - prev.total);
    const double idle = now.idle >= prev.idle ? (double)(now.idle - prev.idle) : 0.0;
    if (stealPct) *stealPct = now.steal >= prev.steal ? (float)((now.steal - prev.steal) * 100.0 / dt) : 0.0f;
    const double busy = dt - idle;
    return busy > 0.0 ? (float)(busy * 100.0 / dt) : 0.0f;
}

void HostStats::Sample(Metrics::Values& out, std::vector<float>& cores)
{
    out = Metrics::Values{};
    cores.clear();
    CpuTicks all;
    std::vector<CpuTicks> perCore;
    double memUsedMb = 0, memTotalMb = 0, diskFreeMb = 0, diskTotalMb = 0;
    uint64_t rx = 0, tx = 0;

#ifdef _WIN32
    FILETIME idleT, kernelT, userT;
    if (GetSystemTimes(&idleT, &kernelT, &userT))
    {
        auto ticks = [](const FILETIME& f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; };
        all.idle = ticks(idleT);
        all.total = ticks(kernelT) + ticks(userT);   // kernel には idle も入っている
    }
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms))
    {
        memTotalMb = ms.ullTotalPhys / MB;
        memUsedMb = (ms.ullTotalPhys - ms.ullAvailPhys) / MB;
    }
    ULARGE_INTEGER freeToMe{}, total{}, freeAll{};
    if (GetDiskFreeSpaceExA(diskPath.c_str(), &freeToMe, &total, &freeAll))
    {
        diskFreeMb = freeToMe.QuadPart / MB;
        diskTotalMb = total.QuadPart / MB;
    }
#else
    // /proc/stat：cpu  user nice system idle iowait irq softirq steal …（コアごとは cpu0・cpu1 …）
    {
        std::ifstream f("/proc/stat");
        std::string line;
        while (std::getline(f, line) && line.rfind("cpu", 0) == 0)
        {
            std::istringstream in(line);
            std::string name;
            uint64_t v[8] = {};
            in >> name;
            for (uint64_t& x : v) in >> x;
            CpuTicks t;
            for (uint64_t x : v) t.total += x;
            t.idle = v[3] + v[4];
            t.steal = v[7];
            if (name == "cpu") all = t;
            else perCore.push_back(t);
        }
    }
    {
        std::ifstream f("/proc/meminfo");
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string text = ss.str();
        const uint64_t totalKb = MemInfoKb(text, "MemTotal:");
        const uint64_t availKb = MemInfoKb(text, "MemAvailable:");
        memTotalMb = totalKb / 1024.0;
        memUsedMb = (totalKb > availKb ? totalKb - availKb : 0) / 1024.0;
    }
    struct statvfs vfs {};
    if (statvfs(diskPath.c_str(), &vfs) == 0)
    {
        diskFreeMb = (double)vfs.f_bavail * vfs.f_frsize / MB;
        diskTotalMb = (double)vfs.f_blocks * vfs.f_frsize / MB;
    }
    // /proc/net/dev：「名前: 受けたバイト … (8つ目の後) 送ったバイト …」。lo（自分の中）は数えない
    {
        std::ifstream f("/proc/net/dev");
        std::string line;
        while (std::getline(f, line))
        {
            const size_t colon = line.find(':');
            if (colon == std::string::npos) continue;
            std::string name = line.substr(0, colon);
            name.erase(0, name.find_first_not_of(' '));
            if (name == "lo") continue;
            std::istringstream in(line.substr(colon + 1));
            uint64_t v[9] = {};
            for (uint64_t& x : v) in >> x;
            rx += v[0];
            tx += v[8];
        }
    }
#endif

    const int64_t now = SteadyMs();
    float cpu = 0.0f, steal = 0.0f;
    double rxKbps = 0.0, txKbps = 0.0;
    if (hasPrev)
    {
        cpu = Percent(all, prevAll, &steal);
        for (size_t i = 0; i < perCore.size(); ++i)
            cores.push_back(i < prevCores.size() ? Percent(perCore[i], prevCores[i], nullptr) : 0.0f);
        const double sec = (now - prevMs) / 1000.0;
        if (sec > 0.0)
        {
            rxKbps = rx >= prevRx ? (rx - prevRx) / 1024.0 / sec : 0.0;
            txKbps = tx >= prevTx ? (tx - prevTx) / 1024.0 / sec : 0.0;
        }
    }
    hasPrev = true;
    prevAll = all;
    prevCores = perCore;
    prevRx = rx;
    prevTx = tx;
    prevMs = now;

    const double vals[] = { cpu, steal, memUsedMb, memTotalMb, diskFreeMb, diskTotalMb, rxKbps, txKbps };
    for (double x : vals) out.v[out.n++] = (float)x;
}