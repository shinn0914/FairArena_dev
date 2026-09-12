/**
 * @file SessionStore.h
 * @brief 進行中の試合への復帰鍵を exe の隣に保存する。
 *        クラッシュや Alt+F4 でプロセスが消えても、次回起動で復帰できるようにする。
 */
#pragma once
#include <cstdint>
#include <string>

class SessionStore
{
public:
    /// @brief 保存先の接尾辞。デバッグで複数起動するときの衝突を避ける。
    static void SetProfile(const std::string& profile);

    /// @brief マッチ成立時に呼ぶ。復帰に必要な鍵と時刻を書き出す。
    static void Save(uint32_t sessionID, uint64_t token, const std::string& serverIp);

    /// @brief 試合が決着したら呼ぶ。記録を消す。
    static void Clear();

    /// @brief 有効な記録があれば true。古すぎるものは無効として消す。
    /// @param maxAgeSec これより古い記録は復帰に使わない
    static bool Load(uint32_t& sessionID, uint64_t& token, std::string& serverIp,
        int maxAgeSec);
};