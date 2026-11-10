#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

/**
 * @file Db.h
 * @brief SQLite の薄い包み（ランクサーバーの DB）。接続・準備済みの文・トランザクション。
 *
 *        文は全部、準備済みの文（? の場所に値を入れる）で組み、文字列をつなげて SQL を作らない。
 *        1つの接続は1つのスレッドでだけ使う。書き込みは DbWorker のスレッド1本、読み取りは
 *        スレッドごとの読み取り専用の接続（DbReader）にする。
 */

 /// @brief SQLite の失敗。what() に、何をしていたかと SQLite の文言を入れる
class DbError : public std::runtime_error
{
public:
    explicit DbError(const std::string& what) : std::runtime_error(what) {}
};

/// @brief 準備済みの文。値を入れる場所の番号は 1 から（SQLite と同じ）
class Stmt
{
public:
    Stmt() = default;
    Stmt(sqlite3* db, sqlite3_stmt* st) : db(db), st(st) {}
    ~Stmt();
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    Stmt(Stmt&& o) noexcept;
    Stmt& operator=(Stmt&& o) noexcept;

    Stmt& Bind(int index, int64_t v);
    Stmt& Bind(int index, int v) { return Bind(index, (int64_t)v); }
    Stmt& Bind(int index, double v);
    Stmt& Bind(int index, const std::string& v);
    Stmt& Bind(int index, const char* v) { return Bind(index, std::string(v)); }
    Stmt& BindBlob(int index, const void* data, size_t size);
    Stmt& BindNull(int index);

    /// @brief 1行進める。行があれば true、終わりなら false。失敗は DbError
    bool Step();
    /// @brief 行を返さない文を1回動かす（INSERT・UPDATE など）
    void Run();
    /// @brief 値を入れ直して、もう一度使えるようにする
    void Reset();

    bool        IsNull(int col) const;
    int64_t     Int64(int col) const;
    double      Double(int col) const;
    std::string Text(int col) const;
    std::vector<uint8_t> Blob(int col) const;

private:
    sqlite3* db = nullptr;
    sqlite3_stmt* st = nullptr;
};

/// @brief DB の接続
class Db
{
public:
    enum class Mode { ReadWrite, ReadOnly };

    Db() = default;
    ~Db();
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;
    Db(Db&& o) noexcept;
    Db& operator=(Db&& o) noexcept;

    /**
     * @brief 開く。ReadWrite は無ければ作り、WAL・外部キー・待ち時間・守りの設定を入れる。
     *        ReadOnly は書き込みを断る（query_only）
     */
    void Open(const std::string& path, Mode mode = Mode::ReadWrite);
    void Close();
    bool IsOpen() const { return db != nullptr; }

    /// @brief 値を入れない SQL をそのまま動かす（形の更新など。; で区切って複数でもよい）
    void Exec(const char* sql);
    /// @brief 準備済みの文を作る
    Stmt Prepare(const char* sql);

    int64_t LastInsertId() const;
    int     Changes() const;
    sqlite3* Raw() { return db; }

private:
    sqlite3* db = nullptr;
};

/**
 * @brief トランザクション。作ったときに BEGIN IMMEDIATE（すぐ書き込みの権利を取る）。
 *        Commit を呼ばずに抜けたら ROLLBACK（途中で例外が出たら何も書かない）
 */
class Transaction
{
public:
    explicit Transaction(Db& db);
    ~Transaction();
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    void Commit();

private:
    Db& db;
    bool done = false;
};
