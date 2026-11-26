#pragma once
#include "Db.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>

/**
 * @file DbWorker.h
 * @brief DB への書き込みを1本のスレッドに集める「DB 係」と、スレッドごとの読み取り専用の接続。
 *
 *        1つの接続を複数のスレッドで共有すると、別のスレッドの文が他人のトランザクションに
 *        混ざり、「全部書くか、何も書かないか」が崩れる（ランクの設計 12節）。そこで書き込みは
 *        この係に仕事として渡し、係が1件ずつ順番に動かす。読み取りは別の接続なので書き込みを止めない。
 *        PostgreSQL を起こし直して接続が切れても、係は次の仕事の前につなぎ直す（切れた間の仕事は DbError）。
 */
class DbWorker
{
public:
    DbWorker() = default;
    ~DbWorker() { Stop(); }
    DbWorker(const DbWorker&) = delete;
    DbWorker& operator=(const DbWorker&) = delete;

    /// @brief DB に書き込みでつなぎ、係のスレッドを始める。つなげなければ DbError（スレッドは始めない）
    void Start(const std::string& conninfo);

    /// @brief 渡し済みの仕事を全部終えてから、スレッドを止めて DB を閉じる
    void Stop();

    /**
     * @brief 仕事を渡し、結果を future で受け取る。仕事の中の例外は future の get() で出る。
     *        f は Db& を受け取る関数。係のスレッドで動くので、ほかのスレッドの物を触るときは気をつける
     */
    template <class F>
    auto Run(F f) -> std::future<std::invoke_result_t<F, Db&>>
    {
        using R = std::invoke_result_t<F, Db&>;
        auto task = std::make_shared<std::packaged_task<R(Db&)>>(std::move(f));
        std::future<R> fut = task->get_future();
        Push([task](Db& db) { (*task)(db); });
        return fut;
    }

    /// @brief 待っている仕事の数
    size_t Pending();

private:
    void Push(std::function<void(Db&)> job);
    void Loop();

    Db db;
    std::thread th;
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::function<void(Db&)>> jobs;
    bool stopping = false;
    bool running = false;
};

/**
 * @brief 読み取り専用の接続を、使うスレッドごとに1つずつ開いて使い回す。
 *        HTTP の受け口はスレッドの組（プール）で動くので、スレッドごとに持てば鍵が要らない
 */
class DbReader
{
public:
    explicit DbReader(std::string conninfo) : conninfo(std::move(conninfo)) {}

    /// @brief このスレッドの接続（初めてならつなぐ。切れていたらつなぎ直す）
    Db& Get();

    /// @brief このスレッドの接続を閉じる（試験で使い捨ての表を消す前など）
    void CloseThisThread();

private:
    std::string conninfo;
};
