#pragma once
#include <chrono>
#include <filesystem>
#include <string>

/**
 * @file TestDb.h
 * @brief 試験用の使い捨ての DB のファイル。一時フォルダーに毎回違う名前で作り、消すときは WAL の写しも消す。
 */
namespace TestDb
{
    /// @brief 一時フォルダーの、まだ無い DB のファイルの道
    inline std::string NewPath(const char* name)
    {
        static int seq = 0;
        const auto t = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto p = std::filesystem::temp_directory_path() /
            ("rank_test_" + std::string(name) + "_" + std::to_string(t) + "_" + std::to_string(++seq) + ".db");
        return p.string();
    }

    /// @brief DB のファイルと、WAL の写し（-wal・-shm）を消す
    inline void Remove(const std::string& path)
    {
        std::error_code ec;
        std::filesystem::remove(path, ec);
        std::filesystem::remove(path + "-wal", ec);
        std::filesystem::remove(path + "-shm", ec);
    }
}
