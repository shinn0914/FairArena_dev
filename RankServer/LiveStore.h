#pragma once
#include "Link/AdminMessages.h"
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

/**
 * @file LiveStore.h
 * @brief 各サーバーと機械の「今の数字」と、直近1時間の毎秒の値をメモリに持つ（管理と検知の段 M2）。
 *
 *        書くのは集める係（Collector）のスレッド、読むのは HTTP のスレッド。中は1つの鍵で守り、
 *        読む側には写しを返す。値は種類ごとに決まった並びの数（名前は Metrics::Fields）で持つので、
 *        API・画面・あとの DB の列も、同じ並びを使える。
 */
namespace Metrics
{
    /// @brief 数字を持つものの種類。1〜4 は ServiceKind と同じ番号
    enum class Kind : uint8_t
    {
        Host = 0,
        GameServer = 1,
        Lobby = 2,
        MatchMaker = 3,
        Relay = 4,
        Nginx = 5,      ///< nginx の状態の口（EC2 だけ）
    };

    /// @brief 1つの時刻の値の上限の数
    constexpr int MAX_FIELDS = 20;

    /// @brief API と画面で使う名前（"host"・"gameserver"・"lobby"・"matchmaker"・"relay"・"nginx"）
    const char* KindName(Kind k);
    /// @brief 名前から種類。知らない名前なら false
    bool KindFromName(const std::string& name, Kind& out);
    /// @brief 値の名前（並び順）。単位は名前の終わりに付ける（_pct・_mb・_ms・_kbps など）
    const std::vector<std::string>& Fields(Kind k);

    /// @brief 1つの時刻の値（並びは Fields と同じ）
    struct Values
    {
        std::array<float, MAX_FIELDS> v{};
        int n = 0;
    };
}

/// @brief サービス1つの今の様子（写し）
struct ServiceInfo
{
    Metrics::Kind kind = Metrics::Kind::GameServer;
    uint16_t    port = 0;
    std::string state;            ///< "up"（動いている）・"down"（止まっている）・"stopped"（停止の合図で止めた）
    int64_t     sinceMs = 0;      ///< 今の state になった時刻（down は最後に便りがあった時刻）
    int64_t     startedMs = 0;    ///< 今の（最後の）プロセスが起動した時刻
    uint32_t    restarts = 0;     ///< ランクサーバーが見ている間に起動し直した回数
    uint16_t    clientVersion = 0;
    uint16_t    internalVersion = 0;
    uint32_t    buildHash = 0;
    std::string build;
    bool        hasValues = false;   ///< まだ Metrics が1回も来ていなければ false
    int64_t     lastMs = 0;          ///< 最後の Metrics の時刻
    Metrics::Values last;
};

/// @brief 機械の今の様子（写し）
struct HostInfo
{
    bool hasValues = false;
    int64_t lastMs = 0;
    Metrics::Values last;
    std::vector<float> cores;   ///< コアごとの CPU の使用率（%）。読めない所（Windows）では空
};

/// @brief 履歴。メモリの毎秒の値では mx は v と同じ。DB の値では v が平均、mx が最大
struct Series
{
    int64_t stepMs = 1000;
    std::vector<int64_t> t;
    std::vector<Metrics::Values> v;
    std::vector<Metrics::Values> mx;
};

/// @brief 出来事1件（DB の events の1行）
struct EventRow
{
    int64_t     ts = 0;
    std::string source;   ///< "gameserver:7800" など。ランクサーバー自身は "rank"
    int         level = 0;   ///< 0 情報・1 注意・2 警告
    std::string code;     ///< 種類（英小文字・数字・_）
    std::string text;
};

/// @brief 出来事の重さ
namespace EventLevel
{
    constexpr int INFO = 0;
    constexpr int WARN = 1;
    constexpr int ALERT = 2;
}

class LiveStore
{
public:
    /// @brief これだけ便りが無ければ「止まっている」
    static constexpr int64_t DOWN_MS = 3000;
    /// @brief 毎秒の値を持つ長さ
    static constexpr int64_t KEEP_MS = 60LL * 60 * 1000;

    // ---- 集める係から ----
    /// @brief 名乗り。同じ種類とポートで起動の ID が変わっていたら、起動し直したと数える
    void OnHello(const AdminHello& h, int64_t now);
    /**
     * @brief 毎秒の数字。形が違えば false（呼んだ側が接続を切る）。
     *        stored には入れた値（CPU の使用率を出した後）、waits にはロビーの待ち時間を返す（DB に残すため）。
     *        古い接続の残りで捨てたときは、stored の n が 0 になる
     */
    bool OnMetrics(ServiceKind kind, uint16_t port, uint64_t instanceId, const uint8_t* body, size_t size, int64_t now,
        Metrics::Values* stored = nullptr, std::vector<uint32_t>* waits = nullptr);
    /// @brief 停止の合図で止めた
    void OnBye(ServiceKind kind, uint16_t port, uint64_t instanceId, int64_t now);
    /// @brief 接続が切れた（Bye の後なら何も変えない）
    void OnDisconnect(ServiceKind kind, uint16_t port, uint64_t instanceId, int64_t now);
    /// @brief 機械の数字（並びは Fields(Kind::Host)）
    void OnHost(const Metrics::Values& v, const std::vector<float>& cores, int64_t now);
    /// @brief nginx の数字（並びは Fields(Kind::Nginx)）
    void OnNginx(const Metrics::Values& v, int64_t now);
    /// @brief 時間の経過を見る（つながったまま 3秒便りが無いサービスを「止まっている」の出来事にする）
    void Tick(int64_t now);
    /// @brief 動いている・止まった・起動し直した、の出来事を取り出す（取り出した分は消える）
    std::vector<EventRow> TakeEvents();

    // ---- HTTP から ----
    std::vector<ServiceInfo> Services(int64_t now) const;
    HostInfo Host() const;
    /// @brief nginx の今の値（cores は使わない）
    HostInfo Nginx() const;
    /// @brief sinceMs より後の毎秒の値。kind が Host・Nginx なら port は見ない。無ければ false
    bool History(Metrics::Kind kind, uint16_t port, int64_t sinceMs, Series& out) const;
    /// @brief sinceMs より後に組めた人の待ち時間（ミリ秒、全部のロビー）
    std::vector<uint32_t> LobbyWaits(int64_t sinceMs) const;

private:
    struct Point
    {
        int64_t t;
        Metrics::Values v;
    };
    struct Service
    {
        AdminHello hello{};
        bool connected = false;
        bool bye = false;
        bool downReported = false;  ///< 「止まっている」の出来事を出し済み（次に名乗るまで出さない）
        int64_t upSinceMs = 0;
        int64_t lastSeenMs = 0;     ///< 名乗りか数字が最後に届いた時刻
        int64_t byeMs = 0;
        uint32_t restarts = 0;
        bool hasCpu = false;        ///< 前の CPU 時間を持っているか（使用率は差から出す）
        uint64_t prevCpuUs = 0;
        int64_t prevCpuMs = 0;
        bool hasValues = false;
        int64_t lastMs = 0;
        Metrics::Values last;
        std::deque<Point> points;
    };
    using Key = std::pair<uint8_t, uint16_t>;

    static void Trim(std::deque<Point>& points, int64_t now);

    /// @brief 出来事を足す（鍵を持ったまま呼ぶ）
    void AddEvent(int64_t ts, const Key& key, int level, const char* code, const std::string& text);

    mutable std::mutex mtx;
    std::map<Key, Service> services;
    std::vector<EventRow> events;   ///< まだ取り出していない出来事
    HostInfo host;
    std::deque<Point> hostPoints;
    HostInfo nginx;
    std::deque<Point> nginxPoints;
    std::deque<std::pair<int64_t, uint32_t>> waits;   ///< ロビーの待ち時間（時刻, ミリ秒）
};
