/**
 * @file SceneType.h
 * @brief シーン種別および結果種別の列挙型定義。
 */

#pragma once
#include<cstdint>
#include "Net/GameMode.h"

 /**
  * @enum SceneType
  * @brief シーンの種類。
  */
enum class SceneType
{
    Title,
    Matchmaking, ///< マッチメイキング画面（新規追加）
    Game,
    Result,
    Diagnostics  ///< 接続診断（N1）。タイトルのボタンか、サーバーにつながらなかったときに開く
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
    Cancelled,  ///< 試合が始まらなかった（相手が入ってこない、またはサーバーに届かない）
    Kicked,     ///< 不正な操作が見つかったので、サーバーが試合から外した（版6）
    Left        ///< 自分で試合から抜けた（版7）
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
    // 4人戦の順位表に使う（step4c）
    GameMode   mode = GameMode::Duel;          ///< 試合のモード
    uint8_t    mySlot = 0;                     ///< 自分の席
    uint8_t    teamRounds[MAX_TEAMS] = {};     ///< チームごとの獲得ラウンド数（4人戦は1人1チーム）
};