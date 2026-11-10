/**
 * @file Db.cpp
 * @brief SQLite の薄い包み。
 */
#include "Db.h"
#include "sqlite3.h"

namespace
{
    /// @brief 失敗を DbError にする。何をしていたかと、SQLite の文言を並べる
    [[noreturn]] void Fail(sqlite3* db, const std::string& what)
    {
        throw DbError(what + ": " + (db ? sqlite3_errmsg(db) : "接続がありません"));
    }
}

// ---------------- Stmt ----------------

Stmt::~Stmt()
{
    if (st) sqlite3_finalize(st);
}

Stmt::Stmt(Stmt&& o) noexcept : db(o.db), st(o.st)
{
    o.db = nullptr;
    o.st = nullptr;
}

Stmt& Stmt::operator=(Stmt&& o) noexcept
{
    if (this != &o)
    {
        if (st) sqlite3_finalize(st);
        db = o.db; st = o.st;
        o.db = nullptr; o.st = nullptr;
    }
    return *this;
}

Stmt& Stmt::Bind(int index, int64_t v)
{
    if (sqlite3_bind_int64(st, index, (sqlite3_int64)v) != SQLITE_OK) Fail(db, "値を入れられません");
    return *this;
}

Stmt& Stmt::Bind(int index, double v)
{
    if (sqlite3_bind_double(st, index, v) != SQLITE_OK) Fail(db, "値を入れられません");
    return *this;
}

Stmt& Stmt::Bind(int index, const std::string& v)
{
    // SQLITE_TRANSIENT：SQLite が写しを取る（v は呼んだ人の物なので、すぐ消えてもよい）
    if (sqlite3_bind_text(st, index, v.data(), (int)v.size(), SQLITE_TRANSIENT) != SQLITE_OK)
        Fail(db, "値を入れられません");
    return *this;
}

Stmt& Stmt::BindBlob(int index, const void* data, size_t size)
{
    if (sqlite3_bind_blob(st, index, data, (int)size, SQLITE_TRANSIENT) != SQLITE_OK)
        Fail(db, "値を入れられません");
    return *this;
}

Stmt& Stmt::BindNull(int index)
{
    if (sqlite3_bind_null(st, index) != SQLITE_OK) Fail(db, "値を入れられません");
    return *this;
}

bool Stmt::Step()
{
    const int rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    Fail(db, "文を動かせません");
}

void Stmt::Run()
{
    while (Step()) {}
}

void Stmt::Reset()
{
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
}

bool Stmt::IsNull(int col) const { return sqlite3_column_type(st, col) == SQLITE_NULL; }
int64_t Stmt::Int64(int col) const { return (int64_t)sqlite3_column_int64(st, col); }
double Stmt::Double(int col) const { return sqlite3_column_double(st, col); }

std::string Stmt::Text(int col) const
{
    const unsigned char* p = sqlite3_column_text(st, col);
    const int n = sqlite3_column_bytes(st, col);
    return p ? std::string((const char*)p, (size_t)n) : std::string();
}

std::vector<uint8_t> Stmt::Blob(int col) const
{
    const uint8_t* p = (const uint8_t*)sqlite3_column_blob(st, col);
    const int n = sqlite3_column_bytes(st, col);
    return p ? std::vector<uint8_t>(p, p + n) : std::vector<uint8_t>();
}

// ---------------- Db ----------------

Db::~Db()
{
    Close();
}

Db::Db(Db&& o) noexcept : db(o.db)
{
    o.db = nullptr;
}

Db& Db::operator=(Db&& o) noexcept
{
    if (this != &o)
    {
        Close();
        db = o.db;
        o.db = nullptr;
    }
    return *this;
}

void Db::Open(const std::string& path, Mode mode)
{
    Close();
    const int flags = (mode == Mode::ReadWrite) ? (SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE) : SQLITE_OPEN_READONLY;
    sqlite3* p = nullptr;
    if (sqlite3_open_v2(path.c_str(), &p, flags, nullptr) != SQLITE_OK)
    {
        const std::string msg = p ? sqlite3_errmsg(p) : "メモリが足りません";
        if (p) sqlite3_close(p);
        throw DbError("DB を開けません（" + path + "）: " + msg);
    }
    db = p;

    // 守り：形（スキーマ）の中の関数や仮想表を信じない。DB のファイルを直接いじる文（壊せるもの）を断る
    sqlite3_db_config(db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, nullptr);
    sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr);
    Exec("PRAGMA foreign_keys = ON;");
    Exec("PRAGMA busy_timeout = 5000;");   // ほかの接続が書いている間は 5 秒まで待つ
    if (mode == Mode::ReadWrite)
    {
        // WAL：書いている間も、ほかの接続が読める。synchronous=NORMAL は WAL なら壊れない（落ちても最後の数件が消えるだけ）
        Exec("PRAGMA journal_mode = WAL;");
        Exec("PRAGMA synchronous = NORMAL;");
    }
    else
    {
        Exec("PRAGMA query_only = ON;");
    }
}

void Db::Close()
{
    if (db)
    {
        sqlite3_close_v2(db);
        db = nullptr;
    }
}

void Db::Exec(const char* sql)
{
    char* err = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &err) != SQLITE_OK)
    {
        const std::string msg = err ? err : "不明";
        sqlite3_free(err);
        throw DbError(std::string("SQL を動かせません: ") + msg);
    }
}

Stmt Db::Prepare(const char* sql)
{
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) Fail(db, "文を準備できません");
    return Stmt(db, st);
}

int64_t Db::LastInsertId() const { return (int64_t)sqlite3_last_insert_rowid(db); }
int Db::Changes() const { return sqlite3_changes(db); }

// ---------------- Transaction ----------------

Transaction::Transaction(Db& db) : db(db)
{
    db.Exec("BEGIN IMMEDIATE;");
}

Transaction::~Transaction()
{
    if (!done)
    {
        try { db.Exec("ROLLBACK;"); }
        catch (...) {}   // 片付けの中では投げない
    }
}

void Transaction::Commit()
{
    db.Exec("COMMIT;");
    done = true;
}