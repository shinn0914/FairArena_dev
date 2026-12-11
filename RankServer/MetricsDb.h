#pragma once
#include "DbWorker.h"
#include "LiveStore.h"
#include "MatchDb.h"
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

/**
 * @file MetricsDb.h
 * @brief サーバーの数字を DB に残す係（MetricsRecorder）と、残した物を読む関数（MetricsDb）。管理と検知の段 M2b。
 *
 *        毎秒の値を 10 秒と 60 秒の区切りにまとめ（平均と最大）、区切りが過ぎたら DB 係に渡して書く。
 *        出来事とロビーの待ち時間、終わった試合とつながりの出来事（M3、MatchDb.h）も同じ道で書く。古い行は1時間ごとに消す
 *        （10 秒の値は2日、60 秒の値・出来事・待ち時間・試合・つながりの出来事は30日。設計書 4節）。
 */
namespace MetricsDb
{
    constexpr int64_t DAY_MS = 24LL * 60 * 60 * 1000;
    constexpr int64_t KEEP_10S_MS = 2 * DAY_MS;      ///< 10 秒の値を残す長さ
    constexpr int64_t KEEP_60S_MS = 30 * DAY_MS;     ///< 60 秒の値・出来事・待ち時間を残す長さ
    constexpr int     MAX_POINTS = 1440;             ///< 履歴として返す点の数の上限（グラフの横幅に足りる数）
    constexpr double  CPU_BASELINE_PCT = 10.0;       ///< t3.micro のベースライン（vCPU あたり 10%）。24時間の平均がこれを超えると追加料金

    /// @brief 履歴の範囲。DB の何秒の値を読み、何ミリ秒ずつにまとめて返すか
    struct Range
    {
        int64_t spanMs = 0;
        int     res = 10;          ///< 読む値（10 秒か 60 秒）
        int64_t bucketMs = 10000;  ///< 返す点の間隔（点が MAX_POINTS 以下になるように、res の倍数）
    };
    /// @brief 範囲の名前（6h・24h・7d・30d）から。知らない名前なら false（1h はメモリの毎秒の値なので、ここでは扱わない）
    bool ParseRange(const std::string& name, Range& out);
    /// @brief 長さと読む値から、点が MAX_POINTS 以下になる間隔を決める
    Range MakeRange(int64_t spanMs, int res);

    /// @brief now − 範囲 から後の値を、範囲の間隔でまとめて読む（v は n で重みを付けた平均、mx は最大）
    void LoadSeries(Db& db, Metrics::Kind kind, uint16_t port, const Range& r, int64_t now, Series& out);
    /// @brief sinceMs から後の出来事を、新しい順に最大 limit 件（level 以上だけ）
    std::vector<EventRow> LoadEvents(Db& db, int64_t sinceMs, int minLevel, int limit);
    /// @brief sinceMs から後に組めた人の待ち時間（ミリ秒）
    std::vector<uint32_t> LoadWaits(Db& db, int64_t sinceMs);
    /// @brief 機械の CPU の使用率の平均（%、60 秒の値から）。値が無ければ -1
    double HostCpuAverage(Db& db, int64_t sinceMs);

    /// @brief 機械の送った・受けた量と CPU の平均（60 秒の値から。A3 の今月の費用）
    struct HostTotals
    {
        int64_t seconds = 0;     ///< 値のあった秒の数（ランクサーバーが止まっていた間は入らない）
        int64_t firstMs = 0;     ///< いちばん古い値の区切りの時刻（値が無ければ 0）
        double  txBytes = 0, rxBytes = 0;   ///< 送った・受けたバイト（機械のネットワーク。自分の中の lo は入らない）
        double  cpuAvgPct = -1;  ///< CPU の平均（%）。値が無ければ -1
    };
    HostTotals LoadHostTotals(Db& db, int64_t sinceMs);

    /// @brief 注意と警告の出来事の数
    struct EventCounts
    {
        int warn = 0;
        int alert = 0;
    };
    EventCounts CountEvents(Db& db, int64_t sinceMs);

    /// @brief 値の並びを BLOB（float32 の並び）に・BLOB から
    std::vector<uint8_t> Pack(const Metrics::Values& v);
    Metrics::Values Unpack(const std::vector<uint8_t>& blob);
}

/**
 * @class MetricsRecorder
 * @brief 毎秒の値をまとめて DB 係に渡す。集める係（Collector）のスレッドからだけ呼ぶ（中に鍵は無い）。
 *        DB への書き込みは DB 係のスレッドで、1回の Flush の分を1つのトランザクションで書く。
 */
class MetricsRecorder
{
public:
    explicit MetricsRecorder(DbWorker& worker) : worker(worker) {}

    /// @brief 毎秒の値を1つ足す
    void Add(Metrics::Kind kind, uint16_t port, int64_t ts, const Metrics::Values& v);
    /// @brief ロビーの待ち時間を足す
    void AddWaits(uint16_t port, int64_t ts, const std::vector<uint32_t>& waitsMs);
    /// @brief 出来事を足す
    void AddEvent(EventRow e);
    /// @brief 終わった試合を足す（M3）
    void AddMatch(MatchDb::MatchRow m);
    /// @brief つながりの出来事を足す（M3）
    void AddConn(const MatchDb::ConnRow& c);
    /// @brief 検知を足す（M4b）
    void AddDetection(const MatchDb::DetectRow& d);
    /// @brief 1人分の通信量を足す（A1）
    void AddTraffic(const MatchDb::TrafficRow& t);
    /// @brief 区切りの過ぎた値と、出来事・待ち時間を DB 係に渡す。1時間ごとに古い行も消す。ループで毎回呼ぶ
    void Flush(int64_t now);
    /// @brief 途中の区切りも含めて、全部を DB 係に渡す（止めるとき）
    void FlushAll(int64_t now);
    /// @brief リプレイの置き場所（R2）。1時間ごとに、期限・合計の上限・ディスクの空きで消す。空なら消さない
    void SetReplayDir(std::string dir) { replayDir = std::move(dir); }

    /// @brief 区切りが過ぎてから、遅れて届く値を待つ時間
    static constexpr int64_t GRACE_MS = 2000;
    /// @brief 古い行を消す間隔
    static constexpr int64_t PURGE_INTERVAL_MS = 60LL * 60 * 1000;

private:
    /// @brief まとめている途中の区切り1つ
    struct Bucket
    {
        int64_t start = 0;
        int n = 0;
        int fields = 0;
        std::array<double, Metrics::MAX_FIELDS> sum{};
        std::array<float, Metrics::MAX_FIELDS> mx{};
    };
    /// @brief DB に書く1行
    struct Row
    {
        uint8_t kind = 0;
        uint16_t port = 0;
        int res = 0;
        int64_t ts = 0;
        int n = 0;
        Metrics::Values avg, mx;
    };
    static constexpr int RES[2] = { 10, 60 };

    void Close(const std::pair<uint8_t, uint16_t>& key, int res, Bucket& b);
    void Submit(int64_t now, bool purge);

    DbWorker& worker;
    std::map<std::pair<uint8_t, uint16_t>, std::array<Bucket, 2>> buckets;   ///< [0] は 10 秒、[1] は 60 秒
    std::vector<Row> rows;
    std::vector<EventRow> events;
    std::vector<std::tuple<int64_t, uint16_t, uint32_t>> waits;   ///< 時刻・ポート・待ち時間
    std::vector<MatchDb::MatchRow> matches;   ///< 終わった試合（M3）
    std::vector<MatchDb::ConnRow> conns;      ///< つながりの出来事（M3）
    std::vector<MatchDb::DetectRow> detections;   ///< 検知（M4b）
    std::vector<MatchDb::TrafficRow> traffic;     ///< 1人ずつの通信量（A1）
    int64_t nextPurgeMs = 0;
    std::string replayDir;
};
