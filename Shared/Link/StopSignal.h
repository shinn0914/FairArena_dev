#pragma once
/**
 * @file StopSignal.h
 * @brief 停止の合図を受け取る（S3）。サーバー3つ（ゲーム・ロビー・マッチメイカー）で共通。
 *
 *        合図：Linux は SIGTERM（systemctl stop が送る）と SIGINT（Ctrl+C）、Windows は Ctrl+C と Ctrl+Break。
 *        1回目は Requested() が true になるだけ。各サーバーはループの中でこれを見て、自分で片付けて終わる
 *        （ゲームサーバーは今の試合が全部終わるまで待つ）。
 *        2回目はその場でプロセスを終える（手元で急いで止めたいとき用）。
 *        Windows でコンソールの窓を閉じたときは、今までどおりすぐ終わる。
 *
 *        TcpLink.h より後に読む（Windows では winsock2.h が windows.h を読み込んでいる前提）。
 */
#include <atomic>
#ifndef _WIN32
#include <csignal>
#include <unistd.h>
#endif

namespace StopSignal
{
    /// @brief 合図を受けた回数。atomic<int> は定数で初期化されるので、合図の処理の中から触っても安全
    inline std::atomic<int>& Count()
    {
        static std::atomic<int> n{ 0 };
        return n;
    }

#ifdef _WIN32
    inline BOOL WINAPI Handler(DWORD type)
    {
        if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT) return FALSE;   // 窓を閉じた等は既定どおり終了
        if (Count().fetch_add(1) >= 1) return FALSE;                          // 2回目は既定の処理（終了）に任せる
        return TRUE;
    }
#else
    inline void Handler(int)
    {
        if (Count().fetch_add(1) >= 1) _exit(1);   // 2回目はその場で終える（合図の中で使ってよい関数）
    }
#endif

    /// @brief 起動したらすぐ1回呼ぶ
    inline void Install()
    {
        Count();   // 合図より先に用意しておく
#ifdef _WIN32
        SetConsoleCtrlHandler(Handler, TRUE);
#else
        struct sigaction sa {};
        sa.sa_handler = Handler;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGTERM, &sa, nullptr);
        sigaction(SIGINT, &sa, nullptr);
#endif
    }

    /// @brief 停止の合図を受けたか
    inline bool Requested() { return Count().load() > 0; }
}
