/**
 * @file SceneType.h
 * @brief シーン種別および結果種別の列挙型定義。
 */

#pragma once
#include<cstdint>

 /**
  * @enum SceneType
  * @brief シーンの種類。
  */
enum class SceneType
{
    Title,
    Matchmaking, ///< マッチメイキング画面（新規追加）
    Game,
    Result
};

/**
 * @enum ResultType
 * @brief ゲーム結果の種類。
 */
enum class ResultType
{
    Clear,
    Gameover,
    Disconnect,
    Draw,       ///< the round cap was reached with an equal score
    Cancelled   ///< the match never started (opponent did not join, or server unreachable)
};

/**
 * @struct MatchSummary
 * @brief What the result screen shows. GameScene fills it in when the match
 *        ends and SceneManager hands it to ResultScene. Match stats go here too.
 */
struct MatchSummary
{
    ResultType type = ResultType::Clear;
    uint8_t    myRounds = 0;    ///< rounds this player won
    uint8_t    oppRounds = 0;   ///< rounds the opponent won
};