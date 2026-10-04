/**
 * @file PacketType.h
 * @brief クライアント・サーバー間で共有するパケット種別の列挙型。
 *        GameServer 側の PacketType と値を一致させること。
 */
#pragma once
#include <cstdint>

 /**
  * @enum PacketType
  * @brief パケットの種別。1バイト目に格納してパケットを識別する。
  */
enum class PacketType : uint8_t
{
    GameStart   = 1, ///< サーバー→クライアント: ゲーム開始通知 + playerID
    PlayerInput = 2, ///< クライアント→サーバー: 毎フレーム位置送信
    ShootInput  = 3, ///< クライアント→サーバー: 射撃情報送信
    GameState   = 4, ///< サーバー→クライアント: 両プレイヤー位置・HP
    HitResult   = 5, ///< サーバー→クライアント: 命中結果
    GameEnd     = 6, ///< サーバー→クライアント: 勝敗確定
    RoundEnd    = 7 ,///< ラウンド終了通知
    RoundStart  = 8, ///< ラウンド開始（凍結解除）
    NetSim      = 9, ///< クライアント→サーバー: 疑似ネット設定（デバッグ）
    MapData     = 10, ///< server→client: 選択マップのジオメトリ
    MapSelect   = 11, ///< client→server: 開発用マップ選択
    PeerStatus = 12, ///< server→client: 相手の接続状態と猶予残り
    JoinSession = 13, ///< client→server: セッションIDとトークンで本人確認
    ResumeSession = 14, ///< server→client: 試合途中への復帰
    MatchCancelled = 15, ///< server->client: the joined match will not start; a disconnect follows
};
