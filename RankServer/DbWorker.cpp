/**
 * @file DbWorker.cpp
 * @brief DB 係のスレッドと、スレッドごとの読み取り専用の接続。
 */
#include "DbWorker.h"
#include <map>

void DbWorker::Start(const std::string& conninfo)
{
    Stop();
    db.Open(conninfo, Db::Mode::ReadWrite);   // つなげなければここで DbError（スレッドは始めない）
    {
        std::lock_guard<std::mutex> lk(mu);
        stopping = false;
        running = true;
    }
    th = std::thread([this] { Loop(); });
}

void DbWorker::Stop()
{
    {
        std::lock_guard<std::mutex> lk(mu);
        if (!running) return;
        stopping = true;
    }
    cv.notify_all();
    if (th.joinable()) th.join();
    db.Close();
    std::lock_guard<std::mutex> lk(mu);
    running = false;
}

size_t DbWorker::Pending()
{
    std::lock_guard<std::mutex> lk(mu);
    return jobs.size();
}

void DbWorker::Push(std::function<void(Db&)> job)
{
    {
        std::lock_guard<std::mutex> lk(mu);
        if (!running || stopping) throw DbError("DB 係が止まっています");
        jobs.push_back(std::move(job));
    }
    cv.notify_one();
}

void DbWorker::Loop()
{
    for (;;)
    {
        std::function<void(Db&)> job;
        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [this] { return stopping || !jobs.empty(); });
            // 止めるときも、渡し済みの仕事は全部終える（Ack を待っている人がいるため）
            if (jobs.empty()) return;
            job = std::move(jobs.front());
            jobs.pop_front();
        }
        // 接続が切れていたら（PostgreSQL を起こし直したなど）つなぎ直す。だめなら仕事の中で DbError になる
        try { db.EnsureOpen(); }
        catch (const DbError&) {}
        job(db);   // 例外は packaged_task が future に入れるので、ここまで来ない
    }
}

namespace
{
    /// @brief このスレッドの、つなぎ先ごとの読み取り専用の接続（試験では1つのスレッドで別のつなぎ先を続けて開く）
    std::map<std::string, Db>& ThreadConns()
    {
        thread_local std::map<std::string, Db> conns;
        return conns;
    }
}

Db& DbReader::Get()
{
    auto& conns = ThreadConns();
    auto it = conns.find(conninfo);
    if (it == conns.end())
    {
        Db d;
        d.Open(conninfo, Db::Mode::ReadOnly);
        it = conns.emplace(conninfo, std::move(d)).first;
    }
    else
    {
        it->second.EnsureOpen();   // 切れていたらつなぎ直す（だめなら DbError）
    }
    return it->second;
}

void DbReader::CloseThisThread()
{
    ThreadConns().erase(conninfo);
}