#pragma once
#include "LiveStore.h"
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

/**
 * @file HostStats.h
 * @brief 機械（EC2・手元の PC）の CPU・メモリ・ディスク・送受信を読む。
 *        CPU と送受信は前に読んだ値との差から出すので、1秒ごとに同じ物の Sample を呼ぶ。
 *        Linux：/proc/stat（CPU・スチール・コアごと）・/proc/meminfo・statvfs・/proc/net/dev。
 *        Windows：GetSystemTimes・GlobalMemoryStatusEx・GetDiskFreeSpaceEx（コアごとと送受信は 0 のまま）。
 */
class HostStats
{
public:
    /// @param diskPath ディスクの空きを見る場所（DB を置いているフォルダー）
    explicit HostStats(std::string diskPath) : diskPath(std::move(diskPath)) {}

    /**
     * @brief 今の値を読む（並びは Metrics::Fields(Kind::Host)）。
     *        1回目は差が無いので、CPU と送受信は 0 になる
     */
    void Sample(Metrics::Values& out, std::vector<float>& cores);

private:
    struct CpuTicks
    {
        uint64_t total = 0;
        uint64_t idle = 0;     ///< 使っていない時間（Linux は idle＋iowait）
        uint64_t steal = 0;    ///< ほかの仮想マシンに取られた時間（Linux だけ）
    };
    /// @brief 前の値との差から使用率（%）
    static float Percent(const CpuTicks& now, const CpuTicks& prev, float* stealPct);

    std::string diskPath;
    bool hasPrev = false;
    CpuTicks prevAll;
    std::vector<CpuTicks> prevCores;
    uint64_t prevRx = 0, prevTx = 0;
    int64_t prevMs = 0;
};
