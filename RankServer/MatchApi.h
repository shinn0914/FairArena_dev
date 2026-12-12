#pragma once
#include "HttpApi.h"

/**
 * @file MatchApi.h
 * @brief 試合と回線と公平さの API（設計書 3節・5節 B・C、M3）。どれも GET で、ログインが要る。
 *
 *        /matches/live                     今の試合の一覧（1人ずつの回線と成績。400 試合まで、推移を持つのは 64 試合まで）
 *        /matches/live/{セッション}        今の試合1つと、試合の始めからの1人ずつの推移（毎秒）
 *        /matches?range=&limit=            終わった試合（新しい順）
 *        /matches/{番号}                   終わった試合1つ（1人ずつの成績・回線・公平さ、交戦の組、つながりの出来事、通信量、リプレイ）
 *        /traffic?range=                   範囲の中に終わった試合の通信量の、モードごとのまとめ（1人あたりの上り・下り、1試合の合計。A1）
 *        /fairness?range=                  範囲の中の回線と公平さのまとめ（ATD の前と後・巻き戻しの量・申告と推定の差・推測の外れ方）
 *        /connections?range=&limit=        つながりの出来事（切断・復帰・猶予切れ・引っ越し）のまとめと一覧
 *        /detections?range=&limit=         検知のまとめ（終わった試合の、種類ごとの席の数。人とボットを分ける）と一覧（M4b）
 *        /detections/{セッション}/{席}     1人の検知の記録と、今の数・線までの近さ（今の試合）か、終わりの数とリプレイ（終わった試合）
 *        /replays/{番号}                   終わった試合のリプレイのファイル（検知の記録も入ったそのまま。R4）
 *
 *        セッション ID は 64bit なので、JSON では文字列で出す（JavaScript の数は 53bit までしか正しく持てない）。
 *        range は 1h・6h・24h・7d・30d（無ければ 24h）。
 */
namespace MatchApi
{
    /// @brief 道を登録する。ctx.matches が無ければ何もしない
    void Register(httplib::Server& svr, const HttpApi::Context& ctx);
}
