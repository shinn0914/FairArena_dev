#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

struct pg_conn;
struct pg_result;

/**
 * @file Db.h
 * @brief PostgreSQL（libpq）の薄い包み（ランクサーバーの DB）。接続・文・トランザクション。
 *
 *        文は全部、値の場所を ? にした文で組み、文字列をつなげて SQL を作らない
 *        （? は送る前に $1, $2… に直し、値は SQL とは別に送る）。
 *        1つの接続は1つのスレッドでだけ使う。書き込みは DbWorker のスレッド1本、読み取りは
 *        スレッドごとの読み取り専用の接続（DbReader）にする。
 *        つなぎ先は libpq の接続文字列（例："host=127.0.0.1 dbname=fairarena user=fairarena"）。
 *        パスワードは文字列に書かず、libpq が読むパスワードのファイル（pgpass）か、OS の利用者（peer）で確かめる。
 */

class DbError : public std::runtime_error
{
public:
    explicit DbError(const std::string& what) : std::runtime_error(what) {}
};

class Db;

class Stmt
{
public:
    Stmt() = default;
    Stmt(Db* db, std::string sql) : db(db), sql(std::move(sql)) {}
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

    /// @brief 初めて呼んだときに文を送る。結果の行を1つ進め、行があれば true
    bool Step();
    /// @brief 文を送って終わりまで進める（行を返さない文）
    void Run();
    /// @brief 結果と入れた値を捨てて、同じ文をもう一度使えるようにする
    void Reset();

    bool        IsNull(int col) const;
    int64_t     Int64(int col) const;
    double      Double(int col) const;
    std::string Text(int col) const;
    std::vector<uint8_t> Blob(int col) const;

private:
    /// @brief 送る値。数と文字は文字で送り、バイト列だけはそのまま（binary）送る
    struct Param
    {
        std::string value;
        bool null = true;
        bool binary = false;
    };
    Param& At(int index);
    void Execute();
    void ClearResult();
    const char* Cell(int col) const;

    Db* db = nullptr;
    std::string sql;              // ? を $1, $2… に直した文
    std::vector<Param> params;
    pg_result* res = nullptr;
    int rows = 0;
    int row = -1;                 // 今の行（Step の前は -1）
    bool executed = false;
};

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
     * @brief つなぐ。文字のやり取りは UTF-8。ReadOnly はこの接続での書き込みを断る
     *        （default_transaction_read_only。EC2 ではさらに、読むだけの DB の利用者でつなぐ）
     */
    void Open(const std::string& conninfo, Mode mode = Mode::ReadWrite);
    void Close();
    bool IsOpen() const { return conn != nullptr; }
    /// @brief 接続が切れていたら、同じつなぎ先につなぎ直す（PostgreSQL を起こし直した後など）。つなげなければ DbError
    void EnsureOpen();
    /// @brief つなぎ先の説明（ログ用。パスワードは入らない）
    std::string Describe() const;

    /// @brief 値を入れない SQL をそのまま動かす（表の形の更新など。; で区切って複数でもよい）
    void Exec(const char* sql);
    /// @brief 文を作る（送るのは Step か Run のとき）
    Stmt Prepare(const char* sql);
    /// @brief 最後に動かした文で、足した・直した・消した行の数
    int Changes() const { return changes; }

private:
    friend class Stmt;
    friend class Transaction;
    void Setup();

    pg_conn* conn = nullptr;
    Mode mode = Mode::ReadWrite;
    int changes = 0;
    std::string status;   // 最後に Exec した文の結果の名前（"COMMIT"・"ROLLBACK" など）
};

/**
 * @brief トランザクション。作ったときに BEGIN。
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
