#pragma once
#include "Db.h"
#include <string>

/**
 * @file TestDb.h
 * @brief 試験用の使い捨ての表の置き場。試験用の DB（fairarena_test）の中に試験ごとに別の schema を作り、
 *        つなぎ先（接続文字列）の search_path でそこを指す。消すときは schema ごと消す。
 */
namespace TestDb
{
    /// @brief 試験用の DB のつなぎ先
    inline std::string BaseConn()
    {
#ifdef _WIN32
        return "host=127.0.0.1 dbname=fairarena_test user=fairarena_test";   // パスワードは %APPDATA%\postgresql\pgpass.conf
#else
        return "dbname=fairarena_test user=fairarena_test";                    // EC2：Unix ソケット・OS の利用者で確かめる
#endif
    }

    /// @brief 空の schema を作り、そこを指すつなぎ先を返す（schema の名前は試験の名前＋通し番号）
    inline std::string NewPath(const char* name)
    {
        static int seq = 0;
        const std::string schema = "t_" + std::string(name) + "_" + std::to_string(++seq);
        Db admin;
        admin.Open(BaseConn());
        admin.Exec(("DROP SCHEMA IF EXISTS " + schema + " CASCADE; CREATE SCHEMA " + schema + ";").c_str());
        return BaseConn() + " options='-c search_path=" + schema + "'";
    }

    /// @brief NewPath で作った schema を、中の表ごと消す
    inline void Remove(const std::string& conninfo)
    {
        const std::string key = "search_path=";
        const size_t p = conninfo.rfind(key);
        if (p == std::string::npos) return;
        const size_t b = p + key.size();
        const std::string schema = conninfo.substr(b, conninfo.find('\'', b) - b);
        Db admin;
        admin.Open(BaseConn());
        admin.Exec(("DROP SCHEMA IF EXISTS " + schema + " CASCADE;").c_str());
    }

    /// @brief 無い DB のつなぎ先（つなげないときの試験。後ろの dbname が勝つ）
    inline std::string MissingConn()
    {
        return BaseConn() + " dbname=fairarena_test_missing";
    }
}
