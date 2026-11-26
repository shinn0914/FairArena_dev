/**
 * @file Db.cpp
 * @brief PostgreSQL（libpq）の薄い包み。
 */
#include "Db.h"
#include <libpq-fe.h>
#include <cstdio>
#include <cstdlib>

namespace
{
    /// @brief libpq の文言の終わりの改行を取る
    std::string Trim(std::string s)
    {
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
        return s;
    }

    /// @brief 失敗を DbError にする。何をしていたかと、libpq の文言を並べる
    [[noreturn]] void Fail(PGconn* c, const std::string& what)
    {
        throw DbError(what + ": " + (c ? Trim(PQerrorMessage(c)) : std::string("接続がありません")));
    }

    /**
     * @brief 値の場所の ? を、PostgreSQL の $1, $2… に直す。
     *        引用符（'…' と "…"）の中の ? は文字なので直さない（'' は閉じてすぐ開くのと同じに扱える）
     */
    std::string ToDollar(const char* s)
    {
        std::string out;
        int n = 0;
        char quote = 0;
        for (const char* p = s; *p; ++p)
        {
            const char c = *p;
            if (quote)
            {
                out += c;
                if (c == quote) quote = 0;
            }
            else if (c == '\'' || c == '"')
            {
                quote = c;
                out += c;
            }
            else if (c == '?')
            {
                out += '$';
                out += std::to_string(++n);
            }
            else
            {
                out += c;
            }
        }
        return out;
    }

    /// @brief 動かした文の、足した・直した・消した行の数（行を返す文や数の無い文は 0）
    int CountOf(PGresult* r)
    {
        const char* ct = PQcmdTuples(r);
        return (ct && *ct) ? std::atoi(ct) : 0;
    }
}

// ---------------- Stmt ----------------

Stmt::~Stmt()
{
    ClearResult();
}

Stmt::Stmt(Stmt&& o) noexcept
    : db(o.db), sql(std::move(o.sql)), params(std::move(o.params)), res(o.res), rows(o.rows), row(o.row), executed(o.executed)
{
    o.db = nullptr;
    o.res = nullptr;
}

Stmt& Stmt::operator=(Stmt&& o) noexcept
{
    if (this != &o)
    {
        ClearResult();
        db = o.db; sql = std::move(o.sql); params = std::move(o.params);
        res = o.res; rows = o.rows; row = o.row; executed = o.executed;
        o.db = nullptr; o.res = nullptr;
    }
    return *this;
}

Stmt::Param& Stmt::At(int index)
{
    // SQLite と同じく、送った後に値を入れ直すなら先に Reset が要る（入れ忘れた値が前のまま残らないように）
    if (executed) throw DbError("値を入れられません: 送った後の文です（先に Reset を呼ぶ）");
    if (index < 1 || index > 1000) throw DbError("値を入れられません: 場所の番号が範囲の外です");
    if ((int)params.size() < index) params.resize((size_t)index);
    return params[(size_t)index - 1];
}

Stmt& Stmt::Bind(int index, int64_t v)
{
    Param& p = At(index);
    p.value = std::to_string(v);
    p.null = false;
    p.binary = false;
    return *this;
}

Stmt& Stmt::Bind(int index, double v)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.17g", v);   // 17 桁あれば double に戻したとき同じ値になる
    Param& p = At(index);
    p.value = buf;
    p.null = false;
    p.binary = false;
    return *this;
}

Stmt& Stmt::Bind(int index, const std::string& v)
{
    Param& p = At(index);
    p.value = v;
    p.null = false;
    p.binary = false;
    return *this;
}

Stmt& Stmt::BindBlob(int index, const void* data, size_t size)
{
    Param& p = At(index);
    p.value.assign((const char*)data, size);
    p.null = false;
    p.binary = true;   // バイト列は文字に直さず、そのまま送る（bytea）
    return *this;
}

Stmt& Stmt::BindNull(int index)
{
    Param& p = At(index);
    p.value.clear();
    p.null = true;
    p.binary = false;
    return *this;
}

void Stmt::Execute()
{
    if (!db || !db->conn) throw DbError("文を動かせません: DB につながっていません");
    ClearResult();
    const int n = (int)params.size();
    std::vector<const char*> values((size_t)n);
    std::vector<int> lengths((size_t)n), formats((size_t)n);
    for (int i = 0; i < n; ++i)
    {
        const Param& p = params[(size_t)i];
        values[(size_t)i] = p.null ? nullptr : p.value.data();
        lengths[(size_t)i] = (int)p.value.size();
        formats[(size_t)i] = p.binary ? 1 : 0;
    }
    // 結果は文字で受け取る（数は文字から直す。bytea は16進の文字で届く）
    res = PQexecParams(db->conn, sql.c_str(), n, nullptr, n ? values.data() : nullptr,
        n ? lengths.data() : nullptr, n ? formats.data() : nullptr, 0);
    const ExecStatusType st = res ? PQresultStatus(res) : PGRES_FATAL_ERROR;
    if (st != PGRES_TUPLES_OK && st != PGRES_COMMAND_OK)
    {
        const std::string msg = res ? Trim(PQresultErrorMessage(res)) : Trim(PQerrorMessage(db->conn));
        ClearResult();
        throw DbError("文を動かせません: " + msg);
    }
    rows = PQntuples(res);
    row = -1;
    executed = true;
    db->changes = CountOf(res);
}

bool Stmt::Step()
{
    if (!executed) Execute();
    if (row + 1 < rows)
    {
        ++row;
        return true;
    }
    row = rows;
    return false;
}

void Stmt::Run()
{
    if (!executed) Execute();
}

void Stmt::Reset()
{
    ClearResult();
    params.clear();
    executed = false;
}

void Stmt::ClearResult()
{
    if (res)
    {
        PQclear(res);
        res = nullptr;
    }
    rows = 0;
    row = -1;
}

const char* Stmt::Cell(int col) const
{
    if (!res || row < 0 || row >= rows) throw DbError("値を読めません: 今の行がありません");
    if (col < 0 || col >= PQnfields(res)) throw DbError("値を読めません: 列の番号が範囲の外です");
    return PQgetisnull(res, row, col) ? nullptr : PQgetvalue(res, row, col);
}

bool Stmt::IsNull(int col) const { return Cell(col) == nullptr; }

int64_t Stmt::Int64(int col) const
{
    const char* v = Cell(col);
    if (!v) return 0;   // NULL は 0（SQLite のときと同じ）
    if ((v[0] == 't' || v[0] == 'f') && v[1] == '\0') return v[0] == 't' ? 1 : 0;   // 真偽
    char* end = nullptr;
    const long long n = std::strtoll(v, &end, 10);
    if (end && (*end == '.' || *end == 'e' || *end == 'E')) return (int64_t)std::strtod(v, nullptr);   // numeric（avg など）
    return (int64_t)n;
}

double Stmt::Double(int col) const
{
    const char* v = Cell(col);
    return v ? std::strtod(v, nullptr) : 0.0;   // "Infinity"・"NaN" も読める
}

std::string Stmt::Text(int col) const
{
    const char* v = Cell(col);
    return v ? std::string(v, (size_t)PQgetlength(res, row, col)) : std::string();
}

std::vector<uint8_t> Stmt::Blob(int col) const
{
    const char* v = Cell(col);
    if (!v) return {};
    size_t n = 0;
    unsigned char* p = PQunescapeBytea((const unsigned char*)v, &n);   // "\x0a1b…" を元のバイト列に
    if (!p) throw DbError("値を読めません: バイト列に直せません");
    std::vector<uint8_t> out(p, p + n);
    PQfreemem(p);
    return out;
}

// ---------------- Db ----------------

Db::~Db()
{
    Close();
}

Db::Db(Db&& o) noexcept : conn(o.conn), mode(o.mode), changes(o.changes), status(std::move(o.status))
{
    o.conn = nullptr;
}

Db& Db::operator=(Db&& o) noexcept
{
    if (this != &o)
    {
        Close();
        conn = o.conn; mode = o.mode; changes = o.changes; status = std::move(o.status);
        o.conn = nullptr;
    }
    return *this;
}

void Db::Open(const std::string& conninfo, Mode m)
{
    Close();
    // dbname に接続文字列を丸ごと渡すと、libpq が中の項目に分ける（expand_dbname）。
    // 後ろの項目が勝つので、文字のやり取りはいつも UTF-8 になる
    const char* const keys[] = { "dbname", "client_encoding", "fallback_application_name", nullptr };
    const char* const vals[] = { conninfo.c_str(), "UTF8", "fairarena-rank", nullptr };
    PGconn* c = PQconnectdbParams(keys, vals, 1);
    if (!c || PQstatus(c) != CONNECTION_OK)
    {
        const std::string msg = c ? Trim(PQerrorMessage(c)) : std::string("メモリが足りません");
        if (c) PQfinish(c);
        throw DbError("DB につなげません: " + msg);
    }
    conn = c;
    mode = m;
    Setup();
}

void Db::Setup()
{
    // 「もうあるので飛ばした」などのお知らせ（NOTICE）は出さない。注意（WARNING）からは出す
    Exec("SET client_min_messages = warning;");
    if (mode == Mode::ReadOnly) Exec("SET default_transaction_read_only = on;");
}

void Db::Close()
{
    if (conn)
    {
        PQfinish(conn);
        conn = nullptr;
    }
}

void Db::EnsureOpen()
{
    if (!conn) throw DbError("DB を開いていません");
    if (PQstatus(conn) == CONNECTION_OK) return;
    PQreset(conn);   // 同じつなぎ先に、つなぎ直す
    if (PQstatus(conn) != CONNECTION_OK) Fail(conn, "DB につなぎ直せません");
    Setup();
}

std::string Db::Describe() const
{
    if (!conn) return "（つないでいない）";
    const char* host = PQhost(conn);
    return std::string(PQdb(conn)) + "（利用者 " + PQuser(conn) + "、" + (host && *host ? host : "既定の場所") + "）";
}

void Db::Exec(const char* sql)
{
    if (!conn) throw DbError("SQL を動かせません: DB につながっていません");
    PGresult* r = PQexec(conn, sql);
    const ExecStatusType st = r ? PQresultStatus(r) : PGRES_FATAL_ERROR;
    if (st != PGRES_COMMAND_OK && st != PGRES_TUPLES_OK && st != PGRES_EMPTY_QUERY)
    {
        const std::string msg = r ? Trim(PQresultErrorMessage(r)) : Trim(PQerrorMessage(conn));
        if (r) PQclear(r);
        throw DbError("SQL を動かせません: " + msg);
    }
    changes = CountOf(r);
    status = PQcmdStatus(r);
    PQclear(r);
}

Stmt Db::Prepare(const char* sql)
{
    return Stmt(this, ToDollar(sql));
}

// ---------------- Transaction ----------------

Transaction::Transaction(Db& db) : db(db)
{
    db.Exec("BEGIN;");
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
    // 途中の文が失敗していたトランザクションは、COMMIT を送っても PostgreSQL が ROLLBACK にする（失敗とは言わない）
    if (db.status != "COMMIT") throw DbError("書けませんでした: トランザクションの途中で失敗していたので、取り消しました");
}