#pragma once
#include "LiveStore.h"
#include <cstdint>
#include <string>

/**
 * @file NginxStats.h
 * @brief nginx の状態の口（stub_status、EC2 では http://127.0.0.1:8081/nginx_status）を読む（管理と検知の段 M2d）。
 *        つなぎ数は今の値、受けた接続と要求の数は前に読んだ値との差から「1秒あたり」にする。
 *        集める係（Collector）のスレッドが1秒ごとに呼ぶ。読めないとき（手元に nginx が無いなど）は false。
 */
class NginxStats
{
public:
    /// @brief stub_status の素の数
    struct Raw
    {
        uint64_t active = 0, accepts = 0, handled = 0, requests = 0;
        uint64_t reading = 0, writing = 0, waiting = 0;
    };

    /// @param url "http://127.0.0.1:8081/nginx_status" の形
    explicit NginxStats(const std::string& url);

    /// @brief 読んで、今の値にする（並びは Metrics::Fields(Kind::Nginx)）。読めなければ false
    bool Sample(Metrics::Values& out);

    /// @brief stub_status の文を読む。形が違えば false
    static bool Parse(const std::string& body, Raw& out);
    /// @brief 前の値と今の値から、値の並びにする（sec は経った秒。0 以下なら1秒あたりの数は 0）
    static Metrics::Values Compute(const Raw& prev, const Raw& now, double sec, bool hasPrev);

    /// @brief 読む相手と道を分けられたか（"http://" で始まり、道がある）
    bool Valid() const { return !base.empty(); }

private:
    std::string base;   ///< "http://127.0.0.1:8081"
    std::string path;   ///< "/nginx_status"
    bool hasPrev = false;
    Raw prev;
    int64_t prevMs = 0;
};
