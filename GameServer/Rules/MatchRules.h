#pragma once
#include <cstdint>
#include <cstddef>
#include <memory>
#include "Net/GameMode.h"
#include "Net/Packets.h"

/**
 * @file MatchRules.h
 * @brief 試合の進め方（ルール）と、ルールから試合へお願いできることの約束（S2c）。
 *
 *        ルールは ENet もシムも知らない。試合（GameSession）が MatchContext を実装して渡し、
 *        ルールはそれを通して人数・チーム・生死を聞き、送る・戻す・閉じるをお願いする。
 *        今はラウンド制（RoundRules）だけ。リスポーン制などは MatchRules をもう1つ作り、
 *        MakeRules でモードごとに選べば足せる。
 */

/**
 * @class MatchContext
 * @brief ルールから試合へお願いできること。試合（GameSession）が実装する。
 */
class MatchContext
{
public:
    virtual ~MatchContext() = default;

    virtual int     PlayerCount() const = 0;
    virtual uint8_t SlotTeam(int slot) const = 0;   ///< 席のチーム番号
    virtual bool    IsAlive(int slot) const = 0;    ///< このラウンドで倒れていない
    virtual int     Hp(int slot) const = 0;
    virtual bool    IsDropped(int slot) const = 0;  ///< 切断中（猶予の間）

    /// @brief 全員を出現地点（MatchRules::SpawnPoint）へ戻し、シム・入力・武器を初期化する
    virtual void RespawnAll() = 0;
    /// @brief 全員へ、下りの遅延キューを通して送る。同じ tick のヒット結果より後に届く
    virtual void QueueToAll(const void* data, size_t size) = 0;
    /// @brief 全員へ今すぐ送る（信頼あり）
    virtual void SendToAll(const void* data, size_t size) = 0;
    /// @brief 切断中の席を除いて、今すぐ送る（信頼あり）
    virtual void SendToPresent(const void* data, size_t size) = 0;
    /// @brief 決着した。試合の集計を出し、キューを流し切ってから result を全員へ送り、試合を閉じる
    virtual void FinishMatch(const GameEndPacket& result) = 0;
    /// @brief 試合を閉じる。残っている接続を切り、終わったことにする
    virtual void CloseMatch() = 0;
};

/**
 * @class MatchRules
 * @brief 試合の進め方。試合（GameSession）は、決まった場所でこれを呼ぶだけにする。
 */
class MatchRules
{
public:
    virtual ~MatchRules() = default;

    /// @brief 席ごとの出現地点（x, z）
    virtual void SpawnPoint(int slot, int& x, int& z) const = 0;

    /// @brief ラウンドの合間か。合間は入力を受けず、シムも進めない
    virtual bool InInterval() const = 0;
    /// @brief 合間の 1 tick。合間が明けたら全員を戻して、次のラウンドを始める
    virtual void TickInterval(MatchContext& m) = 0;
    /// @brief ラウンド中の 1 tick（シムを進める前）。false なら、この tick はシムを進めない
    virtual bool TickRound(MatchContext& m) = 0;
    /// @brief 誰かが倒れた（その tick の射撃の処理の中から呼ぶ）
    virtual void OnKilled(MatchContext& m) = 0;
    /// @brief 切断の猶予が切れた。勝敗を決めて、試合を閉じる
    virtual void OnGraceExpired(MatchContext& m) = 0;

    /// @brief GameState に載せる、ラウンドの残り tick
    virtual uint16_t RoundRemainTicks() const = 0;
    /// @brief 復帰した人へ送る得点を詰める
    virtual void FillResume(ResumeSessionPacket& rp) const = 0;
};

/// @brief モードに合うルールを作る（今はどのモードもラウンド制）
std::unique_ptr<MatchRules> MakeRules(GameMode mode);
