#pragma once
#include "Db.h"

/**
 * @file Schema.h
 * @brief DB の表の形と、その版の更新。
 *
 *        起動するたびに Migrate を呼び、足りない版の分だけ順に当てる。全部を1つの
 *        トランザクションで当てるので、途中で落ちても半端な形は残らない。表は使う段で足す
 *        （版1＝管理者の表、版2＝サーバーの数字の履歴・出来事・ロビーの待ち時間、
 *        版3＝終わった試合・1人ずつの成績と回線・交戦の組・つながりの出来事、版4＝検知、版5＝試合の通信量、
 *        版6＝プレイヤーのアカウント・ログイン・シーズン・強さ）。
 *        PostgreSQL に引っ越したとき（B2-0）に版1〜5を1つにまとめたので、空の DB は一度に版5になる。
 *        EC2 では、表を作れる DB の利用者（--db-migrate）でつないで呼ぶ。
 */
namespace Schema
{
    /// @brief このランクサーバーが知っている一番新しい版
    constexpr int CURRENT = 6;

    /// @brief 今の DB の版。まだ何も無ければ 0
    int Version(Db& db);

    /**
     * @brief 表の形を CURRENT まで上げて、上げた後の版を返す。
     *        DB の版が CURRENT より新しい（新しいランクサーバーが作った DB）なら、何もせず DbError
     */
    int Migrate(Db& db);
}
