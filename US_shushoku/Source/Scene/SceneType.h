/**
 * @file SceneType.h
 * @brief シーン種別および結果種別の列挙型定義。
 */

#pragma once
#include<cstdint>
#include<string>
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
    Diagnostics, ///< 接続診断（N1）。タイトルのボタンか、サーバーにつながらなかったときに開く
    Account,     ///< ログイン・登録・復旧・アカウント（B2b）。タイトルの右上のボタンから開く
    Records,     ///< 戦績（R3a）。タイトルの右上の「戦績」から開く
    Replay,      ///< リプレイの再生（R3b）。戦績の画面から開き、Esc で戦績へ戻る
    Range        ///< 射撃場。タイトルの左下のボタンから開く。サーバーにつながない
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
    Left,       ///< 自分で試合から抜けた（版7）
    Void        ///< 誰かのありえない入力で、試合ごと終わった。勝ち負けなし（B2d-1）
};

/**
 * @enum ResultReason
 * @brief 「接続が切れました」「試合中止」の理由。結果の画面に1行出す（A2）
 */
enum class ResultReason
{
    None,
    GaveUp,      ///< 繋ぎ直しを続けたが、時間内にサーバーへ戻れなかった
    MatchOver,   ///< 戻ろうとしたら、試合はもう終わっていた（サーバーが「試合は無い」と返した）
    NoOpponent,  ///< ほかの人が時間内に入ってこなかった（サーバーが 15秒で取り消した）
    NoStart,     ///< サーバーから試合の始まりが届かなかった（20秒）
    NoSession,   ///< 始まる前に、サーバーが「この試合は無い」と返した（サーバーが起動し直したなど）
    Version      ///< サーバーとこのゲームの ver が違う
};

/**
 * @struct MatchSummary
 * @brief 結果の画面に出すもの。試合が終わったら GameScene が埋め、
 *        SceneManager が ResultScene へ渡す。試合の記録もここに足す。
 */
struct MatchSummary
{
    ResultType type = ResultType::Clear;
    ResultReason reason = ResultReason::None;   ///< 接続が切れた・試合中止のときの理由（A2）
    uint8_t    myRounds = 0;    ///< このプレイヤーが取ったラウンド数
    uint8_t    oppRounds = 0;   ///< 相手が取ったラウンド数
    // 4人戦の順位表に使う（step4c）
    GameMode   mode = GameMode::Duel;          ///< 試合のモード
    uint8_t    mySlot = 0;                     ///< 自分の席
    uint8_t    teamRounds[MAX_TEAMS] = {};     ///< チームごとの獲得ラウンド数（4人戦は1人1チーム）
    std::string names[MAX_PLAYERS];            ///< 席ごとの呼び方（自分は「あなた」、ほかは表示名かゲスト。B2c）
};