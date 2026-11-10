#pragma once
#include "DbWorker.h"
#include <cstdint>
#include <string>

namespace httplib { class Server; }

/**
 * @file HttpApi.h
 * @brief 管理ページの API（/admin/api/v1/…）の道を受け口に登録する。
 *
 *        画面（ブラウザ）は、ここの API を読んで描くだけ。専用の道具も同じ API を読む（A-1a）。
 *        返事は JSON。時刻は UNIX ミリ秒。全部の返事に Cache-Control: no-store を付ける。
 */
namespace HttpApi
{
    /// @brief 道が使うもの
    struct Context
    {
        DbReader* reader = nullptr;   ///< 読み取り専用の接続（スレッドごと）
        int64_t     startedMs = 0;      ///< ランクサーバーが起動した時刻
        std::string version;            ///< ランクサーバーの版（ビルドの印）
    };

    /// @brief API の頭
    constexpr const char* PREFIX = "/admin/api/v1";

    /// @brief 道を登録する。ctx は受け口が止まるまで生きていること
    void Register(httplib::Server& svr, const Context& ctx);

    /// @brief 受け口の守りの設定（大きさ・待ち時間・スレッドの数）
    void Configure(httplib::Server& svr, int threads);
}

/// @brief 今の時刻（UNIX ミリ秒）
int64_t NowMs();
