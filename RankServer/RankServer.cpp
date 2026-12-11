/**
 * @file RankServer.cpp
 * @brief ランクサーバー（今は管理の部分だけ。管理と検知の段 M1）。
 *
 *        RankServer --port=8080 --admin-port=7791 --db="接続文字列" --http-threads=4 --web=web
 *                   [--db-read="接続文字列"] [--db-migrate="接続文字列"]
 *                   [--nginx-status=http://127.0.0.1:8081/nginx_status]（EC2。nginx の状態も集める）
 *                   [--ticket-key=鍵のファイル]（参加券の署名の鍵。EC2 の既定は /etc/fairarena/ticket_sign.der、B2c）
 *                   [--replay-dir=フォルダー]（リプレイの置き場所。期限・上限・空きで消す。EC2 は /var/lib/fairarena/replays、R2）
 *        RankServer --db=… --create-admin=名前 など（管理者の命令。AdminCli.h）
 *
 *        DB は PostgreSQL。--db は書き込み、--db-read は読み取り、--db-migrate は表を作る・形を上げるときの
 *        つなぎ先（libpq の接続文字列）。省くと --db と同じ。手元の既定は 127.0.0.1 の fairarena
 *        （パスワードは %APPDATA%\postgresql\pgpass.conf）。EC2 では DB の利用者を3つに分けて渡す。
 *
 *        HTTP は 127.0.0.1 でだけ待ち受ける（外からは nginx の 8443 番だけを通す）。
 *        各サーバーの数字は 127.0.0.1:7791 で受ける（集める係のスレッド。Collector.h）。
 *        DB の書き込みは DB 係のスレッド1本、読み取りは HTTP のスレッドごとの読み取り専用の接続。
 *        --dev-no-cert は手元の開発だけ（nginx が無いので、機器の証明書を確かめない）。
 */
#include "AdminCli.h"
#include "Collector.h"
#include "Crypto.h"
#include "DbWorker.h"
#include "HttpApi.h"
#include "LiveStore.h"
#include "MatchApi.h"
#include "MatchStore.h"
#include "MetricsApi.h"
#include "MetricsDb.h"
#include "PlayerApi.h"
#include "Schema.h"
#include "Net/JoinTicket.h"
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
    int adminPort = ADMIN_LINK_PORT;
    std::string dbConn = "host=127.0.0.1 dbname=fairarena user=fairarena";
    std::string readConn, migrateConn;   // 空なら dbConn と同じ
    std::string webDir = "web";
    int threads = 4;
    bool devNoCert = false;
    std::string nginxStatus;
    std::string ticketKeyPath;   // 空なら既定（EC2 は /etc/fairarena/ticket_sign.der、手元は開発用の鍵）
    std::string replayDir;       // 空ならリプレイを消さない（R2） 
    const std::vector<std::string> args(argv + 1, argv + argc);
    for (const auto& a : args)
    {
        std::string v;
        if (ArgValue(a, "--db", v)) dbConn = v;
        else if (ArgValue(a, "--db-read", v)) readConn = v;
        else if (ArgValue(a, "--db-migrate", v)) migrateConn = v;
    }
    if (readConn.empty()) readConn = dbConn;
    if (migrateConn.empty()) migrateConn = dbConn;

    // 管理者の命令なら、それだけ実行して終わる（サーバーとしては起動しない）
    if (AdminCli::HasCommand(args)) return AdminCli::Run(args, dbConn, migrateConn);

    for (const auto& a : args)
    {
        std::string v;
        if (ArgValue(a, "--port", v)) port = std::atoi(v.c_str());
        else if (ArgValue(a, "--admin-port", v)) adminPort = std::atoi(v.c_str());
        else if (ArgValue(a, "--db", v) || ArgValue(a, "--db-read", v) || ArgValue(a, "--db-migrate", v)) {}   // 上で読んだ
        else if (ArgValue(a, "--http-threads", v)) threads = std::atoi(v.c_str());
        else if (ArgValue(a, "--web", v)) webDir = v;
        else if (ArgValue(a, "--nginx-status", v)) nginxStatus = v;
        else if (ArgValue(a, "--replay-dir", v)) replayDir = v;
        else if (ArgValue(a, "--ticket-key", v)) ticketKeyPath = v;
        else if (a == "--dev-no-cert") devNoCert = true;
        else { std::printf("[Rank] 知らない引数: %s\n", a.c_str()); return 2; }
    }
    if (port <= 0 || port > 65535 || adminPort <= 0 || adminPort > 65535 || threads < 1 || threads > 32)
    {
        std::printf("[Rank] 引数の値が範囲の外です（--port と --admin-port は 1〜65535、--http-threads は 1〜32）\n");
        return 2;
    }

    // 表の形を今の版まで上げてから（表を作れる利用者で、いったんつなぐ）、DB 係を書き込みでつなぐ
    DbWorker worker;
    try
    {
        int v = 0;
        {
            Db mig;
            mig.Open(migrateConn);
            v = Schema::Migrate(mig);
        }
        worker.Start(dbConn);
        const std::string where = worker.Run([](Db& db) { return db.Describe(); }).get();
        std::printf("[Rank] DB %s：表の版 %d\n", where.c_str(), v);
    }
    catch (const DbError& e)
    {
        std::printf("[Rank] DB を用意できません: %s\n", e.what());
        return 1;
    }

    // 各サーバーの数字を集める係と、DB に残す係。待ち受けられなくても管理ページ（ログイン）は動かす
    const char* version = "B2c";
    LiveStore live;
    MatchStore matches;   // 今の試合（M3）
    MetricsRecorder recorder(worker);
    recorder.SetReplayDir(replayDir);   // リプレイを1時間ごとに片付ける（R2）
    recorder.AddEvent({ NowMs(), "rank", EventLevel::INFO, "rank_start", std::string("ランクサーバーが起動しました（版 ") + version + "）" });
    // 参加券の署名の鍵（B2c）。無ければ参加券を出さない（ログインした人もゲストとして並ぶ）。出来事は集める係を動かす前に入れる
    SignKeyPair ticketKey;
    std::string ticketKeyMessage;
    const bool hasTicketKey = ChooseTicketSignKey(ticketKeyPath, ticketKey, ticketKeyMessage);
    std::printf("[Rank] 参加券の鍵：%s\n", ticketKeyMessage.c_str());
    if (!hasTicketKey)
        recorder.AddEvent({ NowMs(), "rank", EventLevel::WARN, "ticket_key_missing", "参加券の鍵が無いので、ログインした人もゲストとして並びます：" + ticketKeyMessage });
    Collector collector(live, &recorder, ".");   // ディスクの空きは、動いている場所のディスクで見る（EC2 は DB と同じ1枚）
    collector.SetNginxStatus(nginxStatus);
    collector.SetMatchStore(&matches);
    collector.SetLineups(&worker);   // マッチメイカーの組んだ知らせ・終わりの知らせ（B2c）
    if (collector.Start((uint16_t)adminPort))
    {
        std::printf("[Rank] 管理の連絡口 127.0.0.1:%d で、各サーバーの数字を待ちます\n", adminPort);
    }
    else
    {
        std::printf("[Rank] 管理の連絡口 127.0.0.1:%d で待ち受けられません（ほかのプログラムが使っていないか）\n", adminPort);
        recorder.FlushAll(NowMs());   // 集める係が動かないので、起動の出来事だけここで書く
    }

    DbReader reader(readConn);
    HttpApi::Context ctx;
    ctx.reader = &reader;
    ctx.worker = &worker;
    ctx.startedMs = NowMs();
    ctx.version = version;
    ctx.webDir = webDir;
    ctx.devNoCert = devNoCert;
    ctx.live = &live;
    ctx.matches = &matches;

    if (hasTicketKey) ctx.ticketKey = &ticketKey;   // 参加券の署名の鍵（B2c）
    ctx.replayDir = replayDir;   // リプレイを落とす API（R2b）
    if (devNoCert)
        std::printf("[Rank] 注意：--dev-no-cert で、機器の証明書を確かめません。手元の開発だけで使ってください\n");

    httplib::Server svr;
    HttpApi::Configure(svr, threads);
    HttpApi::Register(svr, ctx);
    MetricsApi::Register(svr, ctx);
    MatchApi::Register(svr, ctx);
    PlayerApi::Register(svr, ctx);   // プレイヤーのアカウント（/api/…。外からは nginx の 443 番。B2a）

    g_server = &svr;
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    std::printf("[Rank] 起動完了 http://127.0.0.1:%d/admin/\n", port);
    std::fflush(stdout);
    const bool ok = svr.listen("127.0.0.1", port);
    g_server = nullptr;

    collector.Stop();
    worker.Stop();   // 渡し済みの書き込みを全部終えてから閉じる
    if (!ok)
    {
        std::printf("[Rank] 127.0.0.1:%d で待ち受けられません（ほかのプログラムが使っていないか）\n", port);
        return 1;
    }
    std::printf("[Rank] 終了しました\n");
    return 0;
}