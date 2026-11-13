#include "Link/MatchReport.h"
#include "Link/TcpLink.h"
#include "Net/GameMode.h"
#include "TestCheck.h"
#include <cmath>
#include <cstring>
#include <limits>

/**
 * @file MatchReportTests.cpp
 * @brief 管理ページへの試合の報告（M3、7791 の版2）の部品の自己試験：値の丸めと頭打ち、
 *        巻き戻しの区切り、名前の写し方、要約の平均・最大・最小、メッセージの大きさ。
 */
namespace MatchReportTest
{
    using Test::Result;
    using Test::Check;
    using namespace MatchReport;

    void Saturate(Result& r)
    {
        Check(r, Sat16(-3.0) == 0 && Sat16(std::numeric_limits<double>::quiet_NaN()) == 0, "MatchReport: 負と NaN は 0");
        Check(r, Sat16(12.4) == 12 && Sat16(12.5) == 13, "MatchReport: 丸める");
        Check(r, Sat16(1.0e9) == 65535, "MatchReport: 16bit の上限で頭打ち");
        Check(r, SatS16(-1.0e9) == -32768 && SatS16(1.0e9) == 32767 && SatS16(-2.6) == -3, "MatchReport: 符号つきも頭打ちと丸め");
        Check(r, Sat8(300.0) == 255 && Sat8(49.6) == 50, "MatchReport: 8bit の上限で頭打ち");
    }

    void Rewind(Result& r)
    {
        Check(r, RewindBucket(0.0) == 0 && RewindBucket(-1.0) == 0, "MatchReport: 巻き戻し 0 以下は最初の区切り");
        Check(r, RewindBucket(0.99) == 0 && RewindBucket(1.0) == 1 && RewindBucket(6.5) == 6, "MatchReport: 1 tick ずつの区切り");
        Check(r, RewindBucket(15.0) == ADMIN_REWIND_BUCKETS - 1 && RewindBucket(60.0) == ADMIN_REWIND_BUCKETS - 1,
            "MatchReport: 15 tick 以上は最後の区切り");
    }

    void Names(Result& r)
    {
        char a[8];
        CopyName(a, "Ledge");
        Check(r, std::strcmp(a, "Ledge") == 0, "MatchReport: 短い名前はそのまま（後ろは 0）");
        char b[4];
        CopyName(b, "Skirmish");
        Check(r, std::memcmp(b, "Skir", 4) == 0, "MatchReport: 長い名前は欄の長さで切る（終わりの 0 なし）");
        char c[8];
        CopyName(c, "A\x01" "B\xE3\x81\x82" "C");
        Check(r, std::strcmp(c, "ABC") == 0, "MatchReport: 見えない字と ASCII 以外は落とす");
        char d[4];
        CopyName(d, nullptr);
        Check(r, d[0] == 0 && d[3] == 0, "MatchReport: 名前が無ければ空");
    }

    void Accum(Result& r)
    {
        SeatAccum a;
        a.AddSecond(20.0, 0.0);
        a.AddSecond(40.0, 3.0);
        a.AddClient(1.0, 2.0, 144.0);
        a.AddClient(3.0, 4.0, 60.0);
        a.AddClient(2.0, 3.0, 120.0);
        AdminSeatSummary s{};
        a.Fill(s);
        Check(r, s.rttAvgMs == 30 && s.rttMaxMs == 40 && s.upLossAvg10 == 15, "MatchReport: RTT の平均と最大、上りのロスの平均");
        Check(r, s.cInLossAvg10 == 20 && s.cJitterAvg10 == 30, "MatchReport: 申告の下りのロスと揺れの平均");
        Check(r, s.cFpsAvg10 == 1080 && s.cFpsMin10 == 600 && s.statSeconds == 3, "MatchReport: FPS の平均と最小、申告の秒数");

        SeatAccum none;
        AdminSeatSummary z{};
        none.Fill(z);
        Check(r, z.rttAvgMs == 0 && z.cFpsMin10 == 0 && z.statSeconds == 0, "MatchReport: 値が無ければ 0 のまま");
    }

    void Sizes(Result& r)
    {
        Check(r, ADMIN_SEATS == MAX_PLAYERS, "MatchReport: 席の数がゲームの最大人数と同じ");
        Check(r, sizeof(AdminMatchSummary) <= TcpLink::MAX_PAYLOAD && sizeof(AdminMatchLive) <= TcpLink::MAX_PAYLOAD,
            "MatchReport: 試合のメッセージが区切り1つに収まる");
        Check(r, ADMIN_PAIRS == MAX_PLAYERS * (MAX_PLAYERS - 1) / 2, "MatchReport: 2人組の数が全部の組み合わせを覆う");
    }
}

void RunMatchReportTests(Test::Result& r)
{
    using namespace MatchReportTest;
    Saturate(r);
    Rewind(r);
    Names(r);
    Accum(r);
    Sizes(r);
}