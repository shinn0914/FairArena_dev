#pragma once
#include <cstdint>

/// @brief 1試合の最大人数と最大チーム数。配列の大きさに使う。
static constexpr int MAX_PLAYERS = 4;
static constexpr int MAX_TEAMS = 4;
/// @brief 表示名の長さの上限（英数字と _、3〜16文字。参加券・並び券・予約・名前の一覧で同じ長さ。B2c）
static constexpr int PLAYER_NAME_MAX = 16;

/// @brief 試合のモード。どのモードも「チーム数 × 1チームの人数」で表す。
enum class GameMode : uint8_t
{
    Duel = 0,        ///< 1対1（1人 × 2チーム）
    Team = 1,        ///< 2対2（2人 × 2チーム）
    FreeForAll = 2,  ///< 4人個人戦（1人 × 4チーム）
};

/// @brief モードごとの人数と勝ち方。
struct ModeRule
{
    uint8_t players;      ///< 1試合の人数
    uint8_t teams;        ///< チーム数
    uint8_t roundsToWin;  ///< 何ラウンド先取で勝ちか
    uint8_t maxRounds;    ///< 引き分けが続いても終わるよう、消化するラウンドの上限
};

/// @brief モードの規則。知らない値は1対1として扱う。
///        Team と FreeForAll の先取数は仮（step2 で遊んでから決める）。
inline const ModeRule& RuleOf(GameMode m)
{
    static const ModeRule rules[] = {
        { 2, 2, 5, 9 },   // Duel
        { 4, 2, 5, 9 },   // Team
        { 4, 4, 3, 9 },   // FreeForAll
    };
    uint8_t i = (uint8_t)m;
    return rules[(i < 3) ? i : 0];
}

/// @brief 席番号からチーム番号を出す。2対2なら席0と2、席1と3が味方。
///        1対1と個人戦では席番号がそのままチーム番号になる。
///        チームの組み合わせを変えたいときは、マッチングサーバーが席の順番を並べ替える。
inline uint8_t TeamOf(GameMode m, uint8_t slot)
{
    return (uint8_t)(slot % RuleOf(m).teams);
}

/// @brief 切れた人の席を、試合が終わるまで空けておくモードか（2対2・4人戦。本人の答え）。
///        ほかの人は待たずに遊び続け、戻るまでその人は毎ラウンド倒れた扱いになる。
///        1対1 は相手が待つことになるので、今までどおり試合を止めて猶予の間だけ待つ
inline bool KeepsSeatUntilEnd(GameMode m)
{
    return RuleOf(m).players > 2;
}
