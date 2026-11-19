/**
 * @file SessionStore.h
 * @brief 進行中の試合への復帰鍵を exe の隣に保存する。
 *        クラッシュや Alt+F4 でプロセスが消えても、次回起動で復帰できるようにする。
 */
#pragma once
#include <cstdint>
#include <string>
#include "Net/SessionToken.h"
#include "Net/GameMode.h"

class SessionStore
{
public:
    /// @brief 保存先の接尾辞。デバッグで複数起動するときの衝突を避ける。
    static void SetProfile(const std::string& profile);

    /// @brief マッチ成立時に呼ぶ。復帰に必要な鍵と、繋ぐゲームサーバーの住所と、時刻を書き出す。
    ///        鍵（SESSION_TOKEN_BYTES バイト）は16進で書く
    static void Save(uint64_t sessionID, const uint8_t* token, const std::string& gameHost, uint16_t gamePort, GameMode mode);


    /// @brief 試合が決着したら呼ぶ。記録を消す。
    static void Clear();

    /// @brief 試合中に定期的に呼ぶ。記録の鍵はそのままで、時刻だけを今に更新する。
    ///        起動時の「古すぎる記録は使わない」判定を、マッチ成立からではなく
    ///        最後に試合中だった時刻から数えるため。
    static void Touch();

    /// @brief 有効な記録があれば true。古すぎるものは無効として消す。
    /// @param token SESSION_TOKEN_BYTES バイトの置き場所
    /// @param mode その試合のモード（版7より前の記録は 1対1）
    /// @param maxAgeSec これより古い記録は復帰に使わない。2対2・4人戦は席が試合の終わりまで空いているので、
    ///        MAX_AGE_KEPT_SEC まで待つ（版7）
    static bool Load(uint64_t& sessionID, uint8_t* token, std::string& gameHost,
        uint16_t& gamePort, GameMode& mode, int maxAgeSec);
    /// @brief 2対2・4人戦の記録を使う上限(s)。試合が終わっていれば、サーバーが「試合は無い」と返す
    static constexpr int MAX_AGE_KEPT_SEC = 3600;
};