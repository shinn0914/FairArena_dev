#include "Db.h"
#include "Schema.h"
#include "TestDb.h"
#include "../GameServerTests/TestCheck.h"

/**
 * @file DbTests.cpp
 * @brief DB の包み（Db・Stmt・Transaction）と、表の形の更新（Schema）の自己試験。
 */
namespace DbTest
{
    using Test::Result;
    using Test::Check;

    /// @brief 開いたときの設定（WAL・外部キー）と、値の出し入れ
    void TestOpenAndValues(Result& r)
    {
        const std::string path = TestDb::NewPath("open");
        {
            Db db;
            db.Open(path);
            Stmt jm = db.Prepare("PRAGMA journal_mode");
            jm.Step();
            Check(r, jm.Text(0) == "wal", "db: 書き込みで開くと WAL になる");
            Stmt fk = db.Prepare("PRAGMA foreign_keys");
            fk.Step();
            Check(r, fk.Int64(0) == 1, "db: 外部キーの確かめが入っている");

            db.Exec("CREATE TABLE t (a INTEGER, b TEXT, c BLOB, d REAL) STRICT;");
            const uint8_t blob[3] = { 1, 0, 255 };
            db.Prepare("INSERT INTO t VALUES (?, ?, ?, ?)")
                .Bind(1, (int64_t)1234567890123).Bind(2, std::string("日本語 'と' \"記号\"")).BindBlob(3, blob, 3).Bind(4, 0.5).Run();
            Check(r, db.LastInsertId() == 1 && db.Changes() == 1, "db: 入れた行の番号と数が分かる");

            Stmt s = db.Prepare("SELECT a, b, c, d FROM t");
            Check(r, s.Step(), "db: 入れた行が読める");
            const auto got = s.Blob(2);
            Check(r, s.Int64(0) == 1234567890123 && s.Text(1) == "日本語 'と' \"記号\"" &&
                got.size() == 3 && got[1] == 0 && got[2] == 255 && s.Double(3) == 0.5,
                "db: 数・文字（記号を含む）・バイト列・小数がそのまま戻る（文字列をつなげて SQL を作らない）");
            Check(r, !s.Step(), "db: 行が終われば Step は false");

            bool threw = false;
            try { db.Exec("INSERT INTO t VALUES ('文字', 1, 2, 3);"); }
            catch (const DbError&) { threw = true; }
            Check(r, threw, "db: STRICT の表に型の違う値を入れると DbError");
        }
        TestDb::Remove(path);
    }

    /// @brief トランザクション：Commit しなければ何も残らない
    void TestTransaction(Result& r)
    {
        const std::string path = TestDb::NewPath("tx");
        {
            Db db;
            db.Open(path);
            db.Exec("CREATE TABLE t (a INTEGER) STRICT;");
            try
            {
                Transaction tx(db);
                db.Exec("INSERT INTO t VALUES (1);");
                throw DbError("途中で失敗");
            }
            catch (const DbError&) {}
            {
                Transaction tx(db);
                db.Exec("INSERT INTO t VALUES (2);");
                tx.Commit();
            }
            Stmt s = db.Prepare("SELECT group_concat(a) FROM t");
            s.Step();
            Check(r, s.Text(0) == "2", "db: 途中で失敗したトランザクションは何も残さず、Commit した物だけが残る");
        }
        TestDb::Remove(path);
    }

    /// @brief 読み取り専用で開くと書き込めない
    void TestReadOnly(Result& r)
    {
        const std::string path = TestDb::NewPath("ro");
        {
            Db w;
            w.Open(path);
            w.Exec("CREATE TABLE t (a INTEGER) STRICT; INSERT INTO t VALUES (7);");
            Db ro;
            ro.Open(path, Db::Mode::ReadOnly);
            Stmt s = ro.Prepare("SELECT a FROM t");
            Check(r, s.Step() && s.Int64(0) == 7, "db: 読み取り専用でも読める");
            bool threw = false;
            try { ro.Exec("INSERT INTO t VALUES (8);"); }
            catch (const DbError&) { threw = true; }
            Check(r, threw, "db: 読み取り専用の接続では書き込みを断る");
        }
        TestDb::Remove(path);

        bool threw = false;
        try { Db d; d.Open(TestDb::NewPath("missing"), Db::Mode::ReadOnly); }
        catch (const DbError&) { threw = true; }
        Check(r, threw, "db: 無い DB を読み取り専用で開こうとすると DbError（作らない）");
    }

    /// @brief 表の形の更新
    void TestSchema(Result& r)
    {
        const std::string path = TestDb::NewPath("schema");
        {
            Db db;
            db.Open(path);
            Check(r, Schema::Version(db) == 0, "schema: 空の DB の版は 0");
            Check(r, Schema::Migrate(db) == Schema::CURRENT && Schema::Version(db) == Schema::CURRENT,
                "schema: 今の版まで上がる");
            Check(r, Schema::Migrate(db) == Schema::CURRENT, "schema: もう一度呼んでも何も変わらない");

            Stmt t = db.Prepare("SELECT count(*) FROM sqlite_schema WHERE type = 'table' AND name IN "
                "('admins', 'admin_devices', 'admin_sessions', 'admin_tokens', 'admin_logins', 'admin_login_failures')");
            t.Step();
            Check(r, t.Int64(0) == 6, "schema: 版1 の管理者の表が6つある");

            // 管理者の名前は大文字と小文字を区別せずに重なりを断る
            db.Exec("INSERT INTO admins (name, password_hash, totp_secret, created_at) VALUES ('Admin', 'h', x'00', 1);");
            bool threw = false;
            try { db.Exec("INSERT INTO admins (name, password_hash, totp_secret, created_at) VALUES ('admin', 'h', x'00', 1);"); }
            catch (const DbError&) { threw = true; }
            Check(r, threw, "schema: 管理者の名前は大文字と小文字だけの違いでも重ならない");

            // 外部キー：無い管理者のトークンは入らない
            threw = false;
            try { db.Exec("INSERT INTO admin_tokens (name, token_hash, admin_id, created_at, expires_at) VALUES ('t', x'01', 999, 1, 2);"); }
            catch (const DbError&) { threw = true; }
            Check(r, threw, "schema: 無い管理者を指すトークンは入らない（外部キー）");

            // 新しいランクサーバーが作った DB は開かない
            db.Exec("UPDATE schema_version SET version = 999;");
            threw = false;
            try { Schema::Migrate(db); }
            catch (const DbError&) { threw = true; }
            Check(r, threw, "schema: 知っている版より新しい DB は、何もせず DbError");
        }
        TestDb::Remove(path);
    }
}

void RunDbTests(Test::Result& r)
{
    DbTest::TestOpenAndValues(r);
    DbTest::TestTransaction(r);
    DbTest::TestReadOnly(r);
    DbTest::TestSchema(r);
}