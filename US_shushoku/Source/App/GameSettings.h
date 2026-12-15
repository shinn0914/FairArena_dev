/**
 * @file GameSettings.h
 * @brief プレイヤーが変更できる設定値。オプション画面と各所から参照する。
 */
#pragma once

 /**
  * @class GameSettings
  * @brief 感度・音量の設定。1つしか存在しないので静的に持つ。
  *        exe と同じ場所の settings.txt に保存し、次回起動時に読み戻す。
  */
class GameSettings
{
public:
    /// @brief 唯一のインスタンスを返す。
    static GameSettings& Get();

    /// @brief settings.txt から読み込む。ファイルが無ければ既定値のまま。
    void Load();
    /// @brief settings.txt へ書き出す。オプションを閉じたときに呼ぶ。
    void Save() const;

    float mouseSensitivity = 0.002f;  ///< マウス1カウントあたりのラジアン
    float masterVolume = 1.0f;        ///< 0.0〜1.0
    float fovDegrees = 70.0f;   ///< 垂直FOV。16:9 で水平約103°

    /// @brief 画面に出せる数字。VALORANT の Settings > Video > Stats と同じ項目に、
    ///        このゲームの ATD（Fairness Delay）と暗号化の状態（Encryption、S）を足した（H2）。
    ///        名前は UiText::StatName。Encryption は文字だけ（グラフにする値が無い）
    enum Stat
    {
        STAT_NETWORK_RTT, STAT_RTT_JITTER, STAT_PACKET_LOSS, STAT_INCOMING_LOSS, STAT_OUTGOING_LOSS,
        STAT_CLIENT_FPS, STAT_SERVER_TICK_RATE, STAT_FAIRNESS_DELAY, STAT_ENCRYPTION, STAT_COUNT
    };
    /// @brief 出し方。VALORANT と同じ4つ（名前は UiText::StatModeName）
    enum StatMode : unsigned char { MODE_HIDE, MODE_TEXT, MODE_GRAPH, MODE_BOTH, MODE_COUNT };
    unsigned char statMode[STAT_COUNT] = {};   ///< 項目ごとの出し方。最初は全部出さない

    /// @brief 通信の経路（N2b）。自動は UDP から試し、つながらなければ 443番の中継へ切り替える
    enum NetRoute : unsigned char { ROUTE_AUTO, ROUTE_ALWAYS_RELAY, ROUTE_COUNT };
    unsigned char netRoute = ROUTE_AUTO;   ///< 設定画面（ESC）で切り替える

    /// @brief 表示の形。全画面は、画面と同じ大きさの枠なしのウィンドウ（ボーダーレス）で行う。
    ///        DXGI の排他的な全画面は使わない（Alt+Tab で暗転する・デバッグしにくい・Windows 10/11 では遅れの差がほとんど無い）
    enum DisplayMode : unsigned char { DISPLAY_WINDOW, DISPLAY_BORDERLESS, DISPLAY_COUNT };
    unsigned char displayMode = DISPLAY_WINDOW;   ///< 設定画面（ESC）か Alt+Enter で切り替える

    /// @brief シューティングエラー。走り・跳び・撃ち続けたときに、照準が開くか。false ならいつも閉じたまま。
    ///        見た目だけで、弾の飛ぶ向きは変わらない
    bool firingError = true;

    /// @brief 描画。「速い」は、マップの模様を先に画像へ焼いておき、影のぼかしを減らす（見え方の有利・不利は変わらない）。
    ///        最初は GPU を見て決める（内蔵なら「速い」。Graphics::Initialize）
    enum GraphicsMode : unsigned char { GRAPHICS_HIGH, GRAPHICS_FAST, GRAPHICS_COUNT };
    unsigned char graphicsMode = GRAPHICS_COUNT;   ///< GRAPHICS_COUNT ＝ まだ決めていない
    bool FastGraphics() const { return graphicsMode == GRAPHICS_FAST; }

    static constexpr float SENS_MIN = 0.0005f;
    static constexpr float SENS_MAX = 0.0060f;

    static constexpr float FOV_MIN = 60.0f;
    static constexpr float FOV_MAX = 75.0f;

private:
    GameSettings() = default;
};