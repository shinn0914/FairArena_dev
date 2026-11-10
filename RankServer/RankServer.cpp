/**
 * @file RankServer.cpp
 * @brief ランクサーバー（今は管理の部分だけ。管理と検知の段 M1）。
 *
 *        RankServer --port=8080 --db=rank_dev.db --http-threads=4 --web=web
 *        RankServer --db=rank_dev.db --create-admin=名前 など（管理者の命令。AdminCli.h）
 *
 *        HTTP は 127.0.0.1 でだけ待ち受ける（外からは nginx の 8443 番だけを通す）。
 *        DB の書き込みは DB 係のスレッド1本、読み取りは HTTP のスレッドごとの読み取り専用の接続。
 *        --dev-no-cert は手元の開発だけ（nginx が無いので、機器の証明書を確かめない）。
 */
#include "AdminCli.h"
#include "Crypto.h"
#include "DbWorker.h"
#include "HttpApi.h"
#include "Schema.h"
#include "httplib.h"
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
    httplib::Server* g_server = nullptr;

    /// @brief Ctrl+C（手元）と SIGTERM（systemd の停止）で受け口を止める
    void OnSignal(int)
    {
        if (g_server) g_server->stop();
    }

    /// @brief "--name=値" の値を読む。無ければ false
    bool ArgValue(const std::string& a, const char* name, std::string& out)
    {
        const std::string p = std::string(name) + "=";
        if (a.rfind(p, 0) != 0) return false;
        out = a.substr(p.size());
        return true;
    }
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // ログは UTF-8（/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる（ほかのサーバーと同じ）
    SetConsoleOutputCP(CP_UTF8);
#endif
    if (!Crypto::Init())
    {
        std::printf("[Rank] libsodium を使えるようにできません\n");
        return 1;
    }

    int port = 8080;
    std::string dbPath = "rank_dev.db";
    std::string webDir = "web";
    int threads = 4;
    bool devNoCert = false;
    const std::vector<std::string> args(argv + 1, argv + argc);
    for (const auto& a : args)
    {
        std::string v;
        if (ArgValue(a, "--db", v)) dbPath = v;
    }

    // 管理者の命令なら、それだけ実行して終わる（サーバーとしては起動しない）
    if (AdminCli::HasCommand(args)) return AdminCli::Run(args, dbPath);

    for (const auto& a : args)
    {
        std::string v;
        if (ArgValue(a, "--port", v)) port = std::atoi(v.c_str());
        else if (ArgValue(a, "--db", v)) dbPath = v;
        else if (ArgValue(a, "--http-threads", v)) threads = std::atoi(v.c_str());
        else if (ArgValue(a, "--web", v)) webDir = v;
        else if (a == "--dev-no-cert") devNoCert = true;
        else { std::printf("[Rank] 知らない引数: %s\n", a.c_str()); return 2; }
    }
    if (port <= 0 || port > 65535 || threads < 1 || threads > 32)
    {
        std::printf("[Rank] 引数の値が範囲の外です（--port は 1〜65535、--http-threads は 1〜32）\n");
        return 2;
    }

    // DB を開いて、表の形を今の版まで上げる（書き込みなので DB 係にやらせる）
    DbWorker worker;
    try
    {
        worker.Start(dbPath);
        const int v = worker.Run([](Db& db) { return Schema::Migrate(db); }).get();
        std::printf("[Rank] DB %s（表の版 %d）\n", dbPath.c_str(), v);
    }
    catch (const DbError& e)
    {
        std::printf("[Rank] DB を用意できません: %s\n", e.what());
        return 1;
    }

    DbReader reader(dbPath);
    HttpApi::Context ctx;
    ctx.reader = &reader;
    ctx.worker = &worker;
    ctx.startedMs = NowMs();
    ctx.version = "M1b";
    ctx.webDir = webDir;
    ctx.devNoCert = devNoCert;
    if (devNoCert)
        std::printf("[Rank] 注意：--dev-no-cert で、機器の証明書を確かめません。手元の開発だけで使ってください\n");

    httplib::Server svr;
    HttpApi::Configure(svr, threads);
    HttpApi::Register(svr, ctx);

    g_server = &svr;
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    std::printf("[Rank] 起動完了 http://127.0.0.1:%d/admin/\n", port);
    std::fflush(stdout);
    const bool ok = svr.listen("127.0.0.1", port);
    g_server = nullptr;

    worker.Stop();   // 渡し済みの書き込みを全部終えてから閉じる
    if (!ok)
    {
        std::printf("[Rank] 127.0.0.1:%d で待ち受けられません（ほかのプログラムが使っていないか）\n", port);
        return 1;
    }
    std::printf("[Rank] 終了しました\n");
    return 0;
}