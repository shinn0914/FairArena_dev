#pragma once
#include "HttpApi.h"

/**
 * @file MetricsApi.h
 * @brief サーバーごとのパフォーマンスの API（設計書 3節・5節 A）。どれも GET で、ログインが要る。
 *
 *        /summary/live                     概要：サービスごとの生死・機械・試合数と人数と並び・CPU の費用・注意と警告の数
 *        /host/live                        機械の今（コアごとの CPU、24時間の平均 CPU とベースラインも）
 *        /host?range=                      機械の履歴
 *        /cost                             今月（UTC の暦の月）の外への転送量と、AWS の料金での費用の見積もり（A3。料金は Pricing.h）
 *        /nginx/live・/nginx?range=        nginx のつなぎ数と要求の数（EC2 だけ）
 *        /services/live                    サービス全部の今（?kind= で種類を絞る）
 *        /gameservers/live・/lobby/live・/matchmaker/live・/relay/live   種類ごとの今（ロビーは待ち時間も）
 *        /services/{種類}/{ポート}?range=  サービス1つの履歴
 *        /lobby?range=                     ロビーの待ち時間の中央値と 95%
 *        /events?range=&level=&limit=      出来事（新しい順）
 *
 *        履歴の range は 1h（メモリの毎秒の値）・6h・24h（DB の 10 秒の値）・7d・30d（DB の 60 秒の値）。
 *        点が 1440 を超えないように、まとめる間隔を広げて返す（series が平均、max が最大）。
 */
namespace MetricsApi
{
    /// @brief 道を登録する。ctx.live が無ければ何もしない
    void Register(httplib::Server& svr, const HttpApi::Context& ctx);
}
