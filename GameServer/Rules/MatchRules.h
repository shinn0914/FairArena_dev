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
    virtual bool    IsOut(int slot) const = 0;      ///< 試合から外された（検知、M4e。戻れないし、出現もしない）
    virtual bool    IsLeft(int slot) const = 0;     ///< 自分で抜けた（戻れない。切断中と同じく毎ラウンド倒れた扱い。版7）

    /// @brief 外れた人を除く全員を出現地点（マップが決める）へ戻し、シム・入力・武器を初期化する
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
    /// @brief ラウンドが終わった（勝ちを数えた後、次のラウンドか試合の終わりの前）。成績を数える（B2d-1）
    virtual void RoundEnded() {}
};

/**
 * @class MatchRules
 * @brief 試合の進め方。試合（GameSession）は、決まった場所でこれを呼ぶだけにする。
 */
class MatchRules
{
public:
    virtual ~MatchRules() = default;

    /// @brief ラウンドの合間か。合間は入力を受けず、シムも進めない
    virtual bool InInterval() const = 0;
    /// @brief 合間の 1 tick。合間が明けたら全員を戻して、次のラウンドを始める
    virtual void TickInterval(MatchContext& m) = 0;
    /// @brief ラウンド中の 1 tick（シムを進める前）。false なら、この tick はシムを進めない
    virtual bool TickRound(MatchContext& m) = 0;
    /// @brief 誰かが倒れた（その tick の射撃の処理の中から呼ぶ）
    virtual void OnKilled(MatchContext& m) = 0;
    /// @brief 切断で試合を止めるか（step2c）。止めている間はシムも入力も進めず、
    ///        試合全体の猶予（OnGraceExpired）を数える。止めないときは、いない人は
    ///        そのラウンドは倒れた扱いになり、席は試合の終わりまで空けておく（版7）。
    ///        自分で抜けた人は戻らないので、その人のためには止めない
    virtual bool ShouldPause(const MatchContext& m) const = 0;
    /// @brief 止めている間の猶予が切れた。勝敗を決めて、試合を閉じる
    virtual void OnGraceExpired(MatchContext& m) = 0;
    /// @brief 止めていないときに、誰かが試合から外れた（検知で外した、M4e）。
    ///        残りで試合を続けるか、決着させるかを決める（自分で抜けた人では呼ばない。試合は決着がつくまで続ける）
    virtual void OnPlayerOut(MatchContext& m) = 0;

    /// @brief GameState に載せる、ラウンドの残り tick
    virtual uint16_t RoundRemainTicks() const = 0;
    /// @brief 復帰した人へ送る得点を詰める
    virtual void FillResume(ResumeSessionPacket& rp) const = 0;
    /// @brief 消化したラウンドの数（引き分けも含む）。管理ページの試合の様子と要約に使う（M3）
    virtual int RoundsPlayed() const = 0;
};

/// @brief モードに合うルールを作る（今はどのモードもラウンド制）
std::unique_ptr<MatchRules> MakeRules(GameMode mode);
