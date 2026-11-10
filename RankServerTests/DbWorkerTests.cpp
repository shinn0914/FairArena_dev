#include "DbWorker.h"
#include "Schema.h"
#include "TestDb.h"
#include "../GameServerTests/TestCheck.h"
#include <set>
#include <thread>
#include <vector>

/**
 * @file DbWorkerTests.cpp
 * @brief DB 係（書き込みを1本のスレッドに集める）と、スレッドごとの読み取り専用の接続の自己試験。
 */
namespace DbWorkerTest
{
    using Test::Result;
    using Test::Check;

    /// @brief 仕事は渡した順に、1本のスレッドで動き、結果と例外が future で戻る
    void TestOrderAndResults(Result& r)
    {
        const std::string path = TestDb::NewPath("worker");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { db.Exec("CREATE TABLE t (n INTEGER) STRICT;"); }).get();

            // ほかのスレッド4本から同時に 50 件ずつ渡す
            std::vector<std::thread> ths;
            std::vector<std::thread::id> workerIds(200);
            for (int k = 0; k < 4; ++k)
                ths.emplace_back([&w, &workerIds, k] {
                std::vector<std::future<void>> fs;
                for (int i = 0; i < 50; ++i)
                {
                    const int n = k * 50 + i;
                    fs.push_back(w.Run([n, &workerIds](Db& db) {
                        workerIds[n] = std::this_thread::get_id();
                        db.Prepare("INSERT INTO t VALUES (?)").Bind(1, n).Run();
                        }));
                }
                for (auto& f : fs) f.get();
                    });
            for (auto& t : ths) t.join();

            const int64_t count = w.Run([](Db& db) {
                Stmt s = db.Prepare("SELECT count(*) FROM t");
                s.Step();
                return s.Int64(0);
                }).get();
                Check(r, count == 200, "worker: 4本のスレッドから同時に渡した 200 件が全部書ける");
                std::set<std::thread::id> ids(workerIds.begin(), workerIds.end());
                Check(r, ids.size() == 1 && *ids.begin() != std::this_thread::get_id(),
                    "worker: 書き込みは全部、DB 係のスレッド1本で動く");

                // 仕事の中の例外は future の get() で出る。係は止まらない
                bool threw = false;
                try { w.Run([](Db& db) { db.Exec("これは SQL ではない"); }).get(); }
                catch (const DbError&) { threw = true; }
                Check(r, threw, "worker: 仕事の中の DbError が future の get() で出る");
                const int after = w.Run([](Db&) { return 42; }).get();
                Check(r, after == 42, "worker: 例外のあとも次の仕事を動かせる");
        }
        TestDb::Remove(path);
    }

    /// @brief 止めるときは渡し済みの仕事を全部終える。止めた後は受けない
    void TestStop(Result& r)
    {
        const std::string path = TestDb::NewPath("stop");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { db.Exec("CREATE TABLE t (n INTEGER) STRICT;"); }).get();
            std::vector<std::future<void>> fs;
            for (int i = 0; i < 100; ++i)
                fs.push_back(w.Run([i](Db& db) { db.Prepare("INSERT INTO t VALUES (?)").Bind(1, i).Run(); }));
            w.Stop();
            bool allDone = true;
            for (auto& f : fs)
                if (f.wait_for(std::chrono::seconds(0)) != std::future_status::ready) allDone = false;
            Check(r, allDone, "worker: Stop は渡し済みの仕事を全部終えてから止まる");

            bool threw = false;
            try { w.Run([](Db&) {}); }
            catch (const DbError&) { threw = true; }
            Check(r, threw, "worker: 止めた後に渡すと DbError（黙って捨てない）");

            Db ro;
            ro.Open(path, Db::Mode::ReadOnly);
            Stmt s = ro.Prepare("SELECT count(*) FROM t");
            s.Step();
            Check(r, s.Int64(0) == 100, "worker: 止める前に渡した 100 件が DB に残っている");
        }
        TestDb::Remove(path);
    }

    /// @brief 読み取り専用の接続はスレッドごとに別の物になり、書き込み中も読める
    void TestReader(Result& r)
    {
        const std::string path = TestDb::NewPath("reader");
        {
            DbWorker w;
            w.Start(path);
            w.Run([](Db& db) { Schema::Migrate(db); }).get();

            DbReader reader(path);
            Db* mine = &reader.Get();
            Check(r, &reader.Get() == mine, "reader: 同じスレッドでは同じ接続を使い回す");
            Db* other = nullptr;
            int otherVersion = -1;
            std::thread t([&] { other = &reader.Get(); otherVersion = Schema::Version(reader.Get()); reader.CloseThisThread(); });
            t.join();
            Check(r, other != mine && otherVersion == Schema::CURRENT, "reader: 別のスレッドには別の接続を開き、同じ DB が読める");

            bool threw = false;
            try { reader.Get().Exec("DELETE FROM admins;"); }
            catch (const DbError&) { threw = true; }
            Check(r, threw, "reader: 読み取り用の接続では書けない");
            reader.CloseThisThread();
        }
        TestDb::Remove(path);
    }
}

void RunDbWorkerTests(Test::Result& r)
{
    DbWorkerTest::TestOrderAndResults(r);
    DbWorkerTest::TestStop(r);
    DbWorkerTest::TestReader(r);
}