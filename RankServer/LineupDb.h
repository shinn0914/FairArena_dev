#pragma once
#include "Crypto.h"
#include "Db.h"
#include "Link/AdminMessages.h"
#include <cstdint>

/**
 * @file LineupDb.h
 * @brief 組んだ試合（B2c）。マッチメイカーの組んだ知らせ（MatchCreated）と終わりの知らせ（MatchClosed）を DB に残し、
 *        「試合中」を見分ける（ランク設計 v8 の12節）。試合中のアカウントには参加券を出さない（二重参加を防ぐ）。
 *        マッチメイカーは返事（Ack）が来るまで送り直すので、同じ知らせが2回以上届く。中身の指紋（SHA-256）で見分け、
 *        同じなら何もしない。同じ試合で中身が違えば書かずに断る（ログに出す）。どちらのときも Ack は返す（送り直しを止める）。
 *        どの関数も DB 係の中で呼ぶ（InMatch は読み取りの接続でもよい）。
 */
namespace LineupDb
{
    /// @brief 組んでからこれだけ過ぎても終わりの知らせが来ない試合は、試合中と見ない（v8 の「期限切れ」）
    constexpr int64_t IN_MATCH_MS = 30LL * 60 * 1000;

    /// @brief lineups.status
    constexpr int STATUS_OPEN = 0;       ///< 組んだ（試合中）
    constexpr int STATUS_FINISHED = 1;   ///< 終わった
    constexpr int STATUS_EXPIRED = 2;    ///< そろわないまま予約が切れた

    enum class Recorded
    {
        New,         ///< 初めての試合。書いた
        Same,        ///< 同じ知らせの2回目。何もしない
        Different,   ///< 同じ試合（セッション・ポート）で中身が違う。書かない
    };

    /// @brief 組んだ知らせの中身の指紋（セッション・ポート・モード・席ごとのアカウント・チーム・印。時刻は入れない）
    Crypto::Bytes Fingerprint(const AdminMatchCreated& m);

    /// @brief 組んだ知らせを残す（1つのトランザクション）。シーズンは組んだ時点の今のシーズン。
    ///        席のアカウントが DB に無ければ（消した・別の DB の券）、その席はゲストとして残す
    Recorded Record(Db& db, const AdminMatchCreated& m, int64_t now);

    /// @brief 終わりの知らせ。状態が「組んだ」のときだけ書き換える（無い試合・もう閉じた試合は何もしない）
    void Close(Db& db, const AdminMatchClosed& m);

    /// @brief そのアカウントが試合中か（組んだまま、組んでから IN_MATCH_MS 以内）
    bool InMatch(Db& db, int64_t accountId, int64_t now);
}
