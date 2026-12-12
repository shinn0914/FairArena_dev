#pragma once
#include "Db.h"
#include "MatchDb.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/**
 * @file ReplayDb.h
 * @brief 試合のリプレイの表（表の版10、R2）。ゲームサーバーが書いたファイルを、どれだけ置いて、いつ消すか。
 *        決まり（R-2a・RS-3b）：人のいる試合は14日、全員がボットの試合は1日。検知で線を越えた人のいる試合は
 *        確かめ待ち（hold）にして最長90日置き、S3 にも送る印を付ける（RS-2b）。置いてある分の合計が 1GB を
 *        超えたら、またはディスクの空きが 1.5GB を切ったら、確かめ待ちでない古い物から消す。
 *        ファイルを消しても行は残す（消した時刻と理由）。試合の行が消えると一緒に消える
 */
namespace ReplayDb
{
    constexpr int64_t DAY_MS = 24LL * 60 * 60 * 1000;
    constexpr int64_t KEEP_HUMAN_MS = 14 * DAY_MS;    ///< 人のいる試合
    constexpr int64_t KEEP_BOT_MS = 1 * DAY_MS;       ///< 全員がボットの試合
    constexpr int64_t KEEP_HOLD_MS = 90 * DAY_MS;     ///< 確かめ待ち（BAN か問題なしを決めるまで、最長）
    constexpr int64_t CAP_BYTES = 1024LL * 1024 * 1024;   ///< 置いてある分の合計の上限

    /// @brief 消した理由（deleted_why）
    enum Why { WHY_EXPIRED = 1, WHY_CAP = 2, WHY_DISK = 3, WHY_MISSING = 4 };
    /// @brief S3 へ送るか（s3）
    enum S3State { S3_NONE = 0, S3_PENDING = 1, S3_SENT = 2 };

    /// @brief replays の1行
    struct ReplayRow
    {
        int64_t matchId = 0;
        std::string file;              ///< 置き場所の中の名前（sessionID_ポート.farp）
        int64_t bytes = 0;
        std::vector<uint8_t> sha256;
        int64_t createdAt = 0;         ///< 試合の終わり
        int64_t keepUntil = 0;         ///< これを過ぎたら消す
        bool hold = false;             ///< 確かめ待ち
        int s3 = S3_NONE;
        int64_t deletedAt = 0;         ///< ファイルを消した時刻（0 は置いてある）
        int deletedWhy = 0;
    };

    /// @brief 試合の要約から、名前・置く期間・確かめ待ちの印を決める（matchId はまだ入らない）
    ReplayRow FromSummary(const MatchDb::MatchRow& m, uint32_t bytes, const uint8_t* sha256);
    /// @brief 書く。その試合（sessionID とポート）が matches に無いか、もう行があれば何もしない（false）
    bool Insert(Db& db, const ReplayRow& r, uint64_t sessionId, int port);
    /// @brief 試合の番号で読む
    bool Load(Db& db, int64_t matchId, ReplayRow& out);

    /// @brief ReadFile の結果（R4）
    enum class FileCheck { Ok, Gone, Corrupt };
    /**
     * @brief 置き場所（dir）のファイルを読み、DB の大きさと指紋で確かめる（プレイヤーと管理者が落とすとき。R4）。
     *        置き場所が無い・消した行・ファイルが無いときは Gone、中身が DB と合わないときは Corrupt
     */
    FileCheck ReadFile(const std::string& dir, const ReplayRow& r, std::string& out);

    /// @brief Clean で消した数
    struct Swept
    {
        int expired = 0, capped = 0, disk = 0, missing = 0;
        int64_t freedBytes = 0;
    };
    /**
     * @brief 期限が過ぎた物、合計の上限を超えた分、ディスクの空きが足りない分を消す（1時間ごと）。
     *        remove(file) はファイルを消して true（もう無かったら false）。freeBytes は今のディスクの空き
     */
    Swept Clean(Db& db, int64_t now, uint64_t freeBytes, const std::function<bool(const std::string&)>& remove);
}
