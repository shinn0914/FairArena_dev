/**
 * @file SceneType.h
 * @brief シーン種別および結果種別の列挙型定義。
 */

#pragma once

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
    Draw        ///< 消化ラウンド上限にスコア同点で到達した
};