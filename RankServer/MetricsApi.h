#pragma once
#include "HttpApi.h"

/**
 * @file MetricsApi.h
 * @brief サーバーごとのパフォーマンスの API（設計書 3節・5節 A）。どれも GET で、ログインが要る。
 *
 *        /summary/live                     概要：サービスごとの生死・機械・試合数と人数と並び
 *        /host/live                        機械の今（コアごとの CPU も）
 *        /host?range=1h                    機械の毎秒の値
 *        /services/live                    サービス全部の今（?kind= で種類を絞る）
 *        /gameservers/live・/lobby/live・/matchmaker/live・/relay/live   種類ごとの今（ロビーは待ち時間も）
 *        /services/{種類}/{ポート}?range=1h  サービス1つの毎秒の値
 *
 *        今の版（M2a）の range は 1h（メモリの毎秒の値）だけ。24h・7d・30d は DB に残す段（M2b）で足す。
 */
namespace MetricsApi
{
    /// @brief 道を登録する。ctx.live が無ければ何もしない
    void Register(httplib::Server& svr, const HttpApi::Context& ctx);
}
