#pragma once
#include <algorithm>
#include <cstdint>

/**
 * @file Pricing.h
 * @brief AWS の料金（東京・オンデマンド・USD）と、月の費用の見積もり（A3）。管理ページの概要の「今月の費用の見積もり」に使う。
 *        2026-11-24 に AWS の公開の価格表（EC2 は 2026-11-23、転送は 2026-11-19 の公開）で確かめた値。料金が変わったらここだけ直す。
 *        無料プランのクレジットや無料利用枠がある間は、実際の請求はここの金額より少ない（0 のこともある）。
 */
namespace Pricing
{
    constexpr const char* CHECKED = "2026-11-24";     ///< 料金を確かめた日
    constexpr double EC2_HOUR = 0.0136;                ///< t3.micro（Linux）の1時間
    constexpr double IPV4_HOUR = 0.005;                ///< 公開 IPv4 アドレス1つの1時間
    constexpr double EBS_GB_MONTH = 0.096;             ///< gp3 の 1GB・月
    constexpr double EBS_GB = 8.0;                     ///< このサーバーのディスク（gp3 8GiB）
    constexpr double FREE_TRANSFER_GB = 100.0;         ///< インターネットへ出る転送の、毎月の無料の分（AWS の全部のサービスの合計）
    constexpr double TRANSFER_GB = 0.114;              ///< 無料の分を超えた 1GB（次の 10TB まで）
    constexpr double CPU_SURPLUS_VCPU_HOUR = 0.05;     ///< unlimited で、ベースラインを超えた分の vCPU 1時間
    constexpr int    VCPUS = 2;                        ///< t3.micro の vCPU

    /// @brief 費用の内訳（USD）
    struct Cost
    {
        double transfer = 0, ec2 = 0, ipv4 = 0, ebs = 0, cpu = 0, total = 0;
    };

    /**
     * @brief hours 時間の費用。txGb はその月にインターネットへ出た量（GB、無料の分を引く前）、
     *        cpuAvgPct は機械の CPU の平均（%、2 vCPU の合計を 100%）、baselinePct は t3.micro のベースライン
     */
    inline Cost Estimate(double hours, double monthHours, double txGb, double cpuAvgPct, double baselinePct)
    {
        Cost c;
        // (std::max) と括弧で包むのは、Windows のヘッダーの max マクロ（winsock2.h を先に読む所がある）に置き換えられないため
        c.transfer = (std::max)(0.0, txGb - FREE_TRANSFER_GB) * TRANSFER_GB;
        c.ec2 = hours * EC2_HOUR;
        c.ipv4 = hours * IPV4_HOUR;
        c.ebs = monthHours > 0 ? EBS_GB * EBS_GB_MONTH * hours / monthHours : 0.0;
        // unlimited の超過の見積もり：平均がベースラインを超えた分だけ、2 vCPU 分を払う（本物は24時間ごとのクレジットで決まる）
        c.cpu = (std::max)(0.0, cpuAvgPct - baselinePct) / 100.0 * VCPUS * hours * CPU_SURPLUS_VCPU_HOUR;
        c.total = c.transfer + c.ec2 + c.ipv4 + c.ebs + c.cpu;
        return c;
    }

    /// @brief nowMs を含む UTC の暦の月の始まり（UNIX ミリ秒）と、その月の日数。AWS の請求は UTC の暦の月で区切る
    inline int64_t MonthStartUtc(int64_t nowMs, int& days)
    {
        // 1970-01-01 からの日数を、年・月・日に直す（Howard Hinnant の civil_from_days）
        const int64_t today = nowMs / 86400000;
        const int64_t z = today + 719468;
        const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
        const int64_t doe = z - era * 146097;
        const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const int64_t mp = (5 * doy + 2) / 153;
        const int64_t d = doy - (153 * mp + 2) / 5 + 1;
        const int64_t m = mp < 10 ? mp + 3 : mp - 9;
        const int64_t y = yoe + era * 400 + (m <= 2 ? 1 : 0);
        static const int DAYS[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
        days = (m == 2 && leap) ? 29 : DAYS[m - 1];
        return (today - (d - 1)) * 86400000;
    }
}
