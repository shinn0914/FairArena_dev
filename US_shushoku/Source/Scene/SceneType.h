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
    Draw,       ///< 得点が並んだままラウンドの上限に届いた
    Cancelled   ///< 試合が始まらなかった（相手が入ってこない、またはサーバーに届かない）
};

/**
 * @struct MatchSummary
 * @brief 結果の画面に出すもの。試合が終わったら GameScene が埋め、
 *        SceneManager が ResultScene へ渡す。試合の記録もここに足す。
 */
struct MatchSummary
{
    ResultType type = ResultType::Clear;
    uint8_t    myRounds = 0;    ///< このプレイヤーが取ったラウンド数
    uint8_t    oppRounds = 0;   ///< 相手が取ったラウンド数
};