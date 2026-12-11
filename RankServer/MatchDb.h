#pragma once
#include "Db.h"
#include "Link/AdminMessages.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

/**
 * @file MatchDb.h
 * @brief 終わった試合とつながりの出来事を DB に残す・読む（管理と検知の段 M3）。
 *
 *        試合の要約（AdminMatchSummary）は matches・match_players・match_atd_pairs の3つの表に、
 *        つながりの出来事（AdminConnEvent）は conn_events に、検知（AdminDetection）は detections に入れる（M4b）。
 *        1人ずつの通信量（AdminSeatTraffic）は match_traffic に入れる（A1）。
 *        どれも30日残す（設計書 4節）。
 *        書くのは DB 係のスレッド（MetricsRecorder がまとめて渡す）、読むのは HTTP のスレッド。
 *        セッション ID は符号なしの 64bit なので、DB には同じビットの符号つきの値で入れ、読むときに戻す。
 */
namespace MatchDb
{
    /// @brief 1人分の成績と回線（match_players の1行）
    struct PlayerRow
    {
        int seat = 0, team = 0, flags = 0, outcome = 0;
        int kills = 0, deaths = 0;
        int drops = 0, reconnects = 0, migrations = 0, stallMaxMs = 0;
        double rttAvgMs = 0, rttMaxMs = 0, upLossPct = 0;
        double downLossPct = 0, jitterMs = 0, fpsAvg = 0, fpsMin = 0;   ///< クライアントの申告の平均
        int statSeconds = 0;
        double downAvgMs = 0, atdAvgMs = 0;
        int64_t engagedTicks = 0;
        int64_t shots = 0, declared = 0, clamped = 0;
        double viewDiff = 0, viewAbs = 0;   ///< 申告 − 推定 の平均と、その絶対値の平均（tick）
        std::array<int64_t, ADMIN_REWIND_BUCKETS> rewind{};
        int64_t guesses = 0, holds = 0, judged = 0, moveMiss = 0, fireMiss = 0, aimMiss = 0;
        double aimErrDeg = 0;
        // ---- 検知（表の版4、M4b）----
        bool detected = false;   ///< 検知を数えていた（版3のゲームサーバーで、--detect が off でない）
        std::array<int64_t, ADMIN_DETECT_KINDS> detect{};   ///< 種類ごとの回数
        double speedMax = 0;     ///< いちばん速かった窓（倍。0 はまだ比べていない）
        int oldViewMax = 0;      ///< 窓の中の古い申告の回数の最大
        int detectLine = 0;      ///< 外す線を越えた種類 + 1（0 は越えていない）
        // ---- 成績（表の版9、B2d-1）。版5までのゲームサーバーの試合は hasResult が false ----
        bool hasResult = false;
        int damage = 0, hits = 0, headHits = 0, fired = 0, assists = 0, firstKills = 0;
        int roundsIn = 0, roundsSurvived = 0;
        int goneLead = -1, goneRound = -1;   ///< 最後に抜けた・切れた・外れたときの得点と消化したラウンド（-1 は最後までいた）
    };

    /// @brief 交戦した2人組（match_atd_pairs の1行）
    struct PairRow
    {
        int a = 0, b = 0;
        int64_t ticks = 0;
        double rawDiffMs = 0, effDiffMs = 0;
    };

    /// @brief 終わった試合1つ（matches の1行と、その人・組）
    struct MatchRow
    {
        int64_t  id = 0;          ///< DB の番号（書くときは使わない）
        uint64_t sessionId = 0;
        int      port = 0;
        int      mode = 0;
        std::string map;
        int64_t  startedMs = 0, endedMs = 0;
        int      endReason = 0, winnerTeam = 0, rounds = 0;
        std::array<int, ADMIN_SEATS> teamRounds{};
        bool     atdOn = true;
        int      seats = 0;
        std::vector<PlayerRow> players;
        std::vector<PairRow> pairs;
        std::vector<uint8_t> fingerprint;   ///< 書くときだけ：要約の中身の SHA-256（版6のゲームサーバーから。空なら残さない）
    };

    /// @brief つながりの出来事1件（conn_events の1行）
    struct ConnRow
    {
        int64_t  ts = 0;
        int      port = 0;
        uint64_t sessionId = 0;
        int      seat = 0, kind = 0, flags = 0;
        int64_t  valueMs = 0;
    };

    /// @brief 検知1件（detections の1行、M4b）
    struct DetectRow
    {
        int64_t  ts = 0;
        int      port = 0;
        uint64_t sessionId = 0;
        int      seat = 0, kind = 0, stage = 0, flags = 0, seatFlags = 0, mode = 0;
        int64_t  count = 0;
        std::string detail;
        int64_t  matchId = 0;   ///< 読むときだけ：その試合が終わっていれば matches の番号（まだなら 0）
    };

    /// @brief 届いた形から、書く形にする（数を ms・%・度に戻し、名前の欄を文字列にする）。
    ///        hasResult は、後ろに成績が付いている（版6のゲームサーバー）
    MatchRow FromSummary(uint16_t port, const AdminMatchSummary& s, bool hasResult = false);
    ConnRow  FromConn(uint16_t port, const AdminConnEvent& e);
    DetectRow FromDetection(uint16_t port, const AdminDetection& d);

    enum class Inserted
    {
        New,         ///< 初めての試合。書いた
        Same,        ///< 同じ試合がもうある（送り直し）。何もしない
        Different,   ///< 同じ試合（セッション・ポート）で、指紋（中身）が違う。何もしない（B2d-1）
    };
    /// @brief 試合を1つ書く（呼ぶ側のトランザクションの中で）。同じセッションとポートがもうあれば何もしない
    Inserted Insert(Db& db, const MatchRow& m);
    /// @brief つながりの出来事を1件書く（呼ぶ側のトランザクションの中で）
    void InsertConn(Db& db, const ConnRow& c);
    /// @brief 検知を1件書く（呼ぶ側のトランザクションの中で）
    void InsertDetection(Db& db, const DetectRow& d);
    /// @brief before より前に終わった試合（人と組も）と、つながりの出来事・検知を消す
    void Purge(Db& db, int64_t before);

    /// @brief sinceMs より後に終わった試合を、新しい順に最大 limit 件（人も付ける。組は付けない）
    std::vector<MatchRow> List(Db& db, int64_t sinceMs, int limit);
    /// @brief 試合1つ（人と組も）。無ければ false
    bool Load(Db& db, int64_t id, MatchRow& out);
    /// @brief sinceMs より後のつながりの出来事を、新しい順に最大 limit 件
    std::vector<ConnRow> LoadConns(Db& db, int64_t sinceMs, int limit);
    /// @brief 試合1つのつながりの出来事（古い順）
    std::vector<ConnRow> LoadConnsOf(Db& db, uint64_t sessionId, int port);

    /// @brief 範囲の中の、回線と公平さのまとめ（設計書 5節 C）
    struct Fairness
    {
        int matches = 0;
        /// @brief ATD：交戦した組の、ATD の前と後の下りの遅延の差（交戦 tick の重み付きの平均）。ATD を切った試合は別に数える
        struct Atd { int64_t ticks = 0; double rawDiffMs = 0, effDiffMs = 0; };
        Atd atdOn, atdOff;
        /// @brief ラグ補償。人（申告あり）とボット（申告なし）を分ける
        struct View
        {
            int players = 0;
            int64_t shots = 0, declared = 0, clamped = 0;
            double diffAvg = 0, absAvg = 0;   ///< 申告の数の重み付きの平均（tick）
            std::array<int64_t, ADMIN_REWIND_BUCKETS> rewind{};
        };
        View humans, bots;
        /// @brief 入力の推測
        int64_t guesses = 0, holds = 0, judged = 0, moveMiss = 0, fireMiss = 0, aimMiss = 0;
        double aimErrDeg = 0;   ///< 採点した数の重み付きの平均
        /// @brief 回線（人だけ。1人ずつの平均の平均）
        int netPlayers = 0;
        double rttAvgMs = 0, upLossPct = 0, downLossPct = 0, jitterMs = 0;
    };
    Fairness LoadFairness(Db& db, int64_t sinceMs);

    /// @brief 範囲の中の、つながりの出来事のまとめ
    struct ConnStats
    {
        int drops = 0, dropsPaused = 0, backs = 0, outs = 0, migrations = 0, ipChanged = 0;
        int64_t backP50Ms = 0, backMaxMs = 0;     ///< 戻るまでの長さ
        int64_t stallP50Ms = 0, stallMaxMs = 0;   ///< 引っ越しで止まっていた長さ
        int seats = 0, relaySeats = 0;            ///< 範囲の中に終わった試合の席と、そのうち中継の印のある席
    };
    ConnStats LoadConnStats(Db& db, int64_t sinceMs);

    // ---- 検知（M4b）----
    /// @brief sinceMs より後の検知を、新しい順に最大 limit 件
    std::vector<DetectRow> LoadDetections(Db& db, int64_t sinceMs, int limit);
    /// @brief 試合1つの1人の検知（古い順）
    std::vector<DetectRow> LoadDetectionsOf(Db& db, uint64_t sessionId, int seat);
    /// @brief 終わった試合の1人分を、セッションと席で読む。無ければ false
    bool LoadPlayerOf(Db& db, uint64_t sessionId, int seat, int64_t& matchId, PlayerRow& out);

    /// @brief 範囲の中に終わった試合の、検知のまとめ。人とボットを分け、数えていない席は入れない（誤検知を数える元、M4d）
    struct DetectStats
    {
        struct Side
        {
            int seats = 0;                                     ///< 検知を数えていた席
            std::array<int, ADMIN_DETECT_KINDS> seatsWith{};   ///< その種類が1回でもあった席
            std::array<int64_t, ADMIN_DETECT_KINDS> counts{};  ///< 回数の合計
            std::array<int, ADMIN_DETECT_KINDS> lines{};       ///< その種類で外す線を越えた席
            double speedMax = 0;                               ///< いちばん速かった窓（倍）
            int oldViewMax = 0;                                ///< 窓の中の古い申告の回数の最大
        };
        int matches = 0;   ///< 範囲の中に終わった試合（数えていない試合も含む）
        Side humans, bots;
    };
    DetectStats LoadDetectStats(Db& db, int64_t sinceMs);

    // ---- 通信量（A1）----
    constexpr int TRAFFIC_SEAL_BYTES = 24;    ///< 暗号化で増える大きさ（SEAL_OVERHEAD：番号 8B ＋ 改ざん検出の印 16B）
    constexpr int TRAFFIC_ENET_BYTES = 10;    ///< ENet の頭の見積もり（UDP 1つにパケット1個のとき。頭 2〜4B ＋ 命令 6〜8B）
    constexpr int TRAFFIC_IPUDP_BYTES = 28;   ///< IPv4 の頭 20B ＋ UDP の頭 8B

    /// @brief 1人分の通信量（match_traffic の1行）。種類ごとの回数と中身のバイト
    struct TrafficRow
    {
        uint64_t sessionId = 0;   ///< 書くときだけ：どの試合か（ポートと合わせて matches から探す）
        int      port = 0;
        int      seat = 0;
        int64_t  udpInCount = 0, udpInBytes = 0;   ///< 届いた UDP の実際の数と中身（ENet の頭込み）
        std::array<AdminTrafficCell, ADMIN_TRAFFIC_KINDS> up{}, down{};
    };
    TrafficRow FromTraffic(uint16_t port, const AdminSeatTraffic& t);
    /// @brief 1人分を書く（呼ぶ側のトランザクションの中で）。その試合がまだ無ければ書かない（要約の後に届くので、普通はある）
    void InsertTraffic(Db& db, const TrafficRow& t);
    /// @brief 試合1つの通信量（席の順）
    std::vector<TrafficRow> LoadTrafficOf(Db& db, int64_t matchId);

    /// @brief 1つの種類の、4つの段の合計。中身・暗号化の後・ENet の頭込み（見積もり）・回線を流れる大きさ（見積もり）
    struct TrafficLayers
    {
        int64_t count = 0, plain = 0, sealed = 0, enet = 0, wire = 0;
        void Add(const TrafficLayers& o) { count += o.count; plain += o.plain; sealed += o.sealed; enet += o.enet; wire += o.wire; }
    };
    /// @brief 種類と回数・中身から、4つの段を出す。握手と引っ越しは暗号化しない。引っ越しは ENet を通らない
    TrafficLayers Layers(int kind, const AdminTrafficCell& c);

    /// @brief 範囲の中に終わった試合の通信量の、モードごとのまとめ（回線を流れる大きさの見積もり）。結果なしで閉じた試合は入れない
    struct TrafficStats
    {
        struct Mode
        {
            int matches = 0, seats = 0;
            double seatSeconds = 0;              ///< 席の数 × 試合の長さ（秒）の合計
            int64_t upWire = 0, downWire = 0;    ///< 全員の上り・下りの合計
        };
        std::array<Mode, 3> modes{};   ///< 1対1・2対2・4人戦
    };
    TrafficStats LoadTrafficStats(Db& db, int64_t sinceMs);

    /// @brief 符号なしと符号つきの 64bit の行き来（ビットはそのまま）
    int64_t  ToDb(uint64_t v);
    uint64_t FromDb(int64_t v);
}
