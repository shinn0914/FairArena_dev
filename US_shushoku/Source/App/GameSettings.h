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
    bool  showNetStats = false; ///< 回線の数字を常に出す（切ると、悪いものだけ警告で出す。H）

    static constexpr float SENS_MIN = 0.0005f;
    static constexpr float SENS_MAX = 0.0060f;

    static constexpr float FOV_MIN = 60.0f;
    static constexpr float FOV_MAX = 75.0f;

private:
    GameSettings() = default;
};