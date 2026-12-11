#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include "Net/Packets.h"
#include "Net/ReplayFile.h"

/**
 * @file ReplayData.h
 * @brief リプレイ（R3b）：サーバーが書いた試合の記録（Net/ReplayFile.h の形）を、再生の画面が使う形にする。
 *        毎 tick の全員の見た目（Frame）と、キル・ラウンド・得点・名前・マップを、時刻（試合の始まりからの ms）で並べる。
 *        落としたリプレイは %LOCALAPPDATA%\FairArena\replays\<サーバー>\<試合の番号>.farp に置き、2回目からは落とさない（14日で消す）
 */
namespace ReplayData
{
    /// @brief 1 tick の全員
    struct Frame
    {
        uint32_t ms = 0;
        uint32_t tick = 0;
        uint16_t roundRemainTicks = 0;
        uint8_t seats = 0;
        Replay::SeatTick seat[MAX_PLAYERS] = {};
    };

    /// @brief 倒した（HP を 0 にした当たり）
    struct Kill
    {
        uint32_t ms = 0, tick = 0;
        int shooter = 0, target = 0;
        bool head = false;
    };

    /// @brief 1ラウンド（始まりと終わりの ms）
    struct Round
    {
        uint32_t startMs = 0, endMs = 0;
    };

    /// @brief ラウンドが終わった時点の、チームごとの取ったラウンド
    struct Score
    {
        uint32_t ms = 0;
        std::array<uint8_t, MAX_TEAMS> teamRounds{};
    };

    /// @brief 1試合のリプレイ
    struct Match
    {
        Replay::Info info{};
        bool hasMap = false;
        MapDataPacket map{};
        char names[MAX_PLAYERS][PLAYER_NAME_MAX] = {};
        std::vector<Frame> frames;
        std::vector<Kill> kills;
        std::vector<Round> rounds;
        std::vector<Score> scores;
        uint32_t endMs = 0;           ///< 最後の記録の時刻
        uint8_t winnerTeam = 0xFF, endReason = 0;

        /// @brief ms 以前で最後の Frame の番号（無ければ 0）
        size_t FrameAt(uint32_t ms) const;
        /// @brief ms の時点の得点（まだどのラウンドも終わっていなければ全部 0）
        std::array<uint8_t, MAX_TEAMS> ScoreAt(uint32_t ms) const;
        /// @brief ms を含むラウンドの番号（0 から。合間は直前のラウンド）
        int RoundAt(uint32_t ms) const;
    };

    /// @brief バイトの列を読む。形が違えば false
    bool Parse(const std::vector<uint8_t>& bytes, Match& out);
    /// @brief 起動したときに1回：つなぐサーバーを覚え（置き場所をサーバーごとに分ける）、14日より古いリプレイを消す
    void Start(const std::string& serverIp);
    /// @brief 前に落とした試合のリプレイを読む。無い・壊れていれば false
    bool Load(int64_t matchId, Match& out);
    /// @brief 落とした中身を確かめて out に読み、置く。壊れていれば false（置けなかっただけなら true）
    bool Save(int64_t matchId, const std::string& bytes, Match& out);
}
