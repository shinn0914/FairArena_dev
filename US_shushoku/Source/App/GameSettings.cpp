/**
 * @file GameSettings.cpp
 * @brief GameSettings の実装。書式は "キー 値" の1行1項目。
 */
#include "App/GameSettings.h"
#include "App/Debug.h"
#include <fstream>
#include <string>
#include <Windows.h>

namespace
{
    /// @brief exe と同じフォルダの settings.txt のパスを返す。
    ///        カレントディレクトリは VS 実行時と直接起動で異なるため、
    ///        相対パスのままだと保存先が2つに分かれてしまう。
    std::wstring SettingsPath()
    {
        wchar_t buf[MAX_PATH]{};
        GetModuleFileNameW(nullptr, buf, MAX_PATH);

        std::wstring path(buf);
        size_t slash = path.find_last_of(L"\\/");
        if (slash != std::wstring::npos) path.resize(slash + 1);
        return path + L"settings.txt";
    }

    /// @brief 数字の出し方を settings.txt に書くときのキー。並びは GameSettings::Stat と同じ（H2）
    const char* const STAT_KEYS[GameSettings::STAT_COUNT] =
    {
        "stat_rtt", "stat_rtt_jitter", "stat_loss", "stat_loss_in", "stat_loss_out",
        "stat_client_fps", "stat_server_tick", "stat_fairness_delay", "stat_encryption",
    };
}

GameSettings& GameSettings::Get()
{
    static GameSettings instance;
    return instance;
}

void GameSettings::Load()
{
    std::ifstream fs(SettingsPath());
    if (!fs) return;   // 初回起動。既定値のまま使う

    std::string key;
    float value = 0.0f;
    while (fs >> key >> value)
    {
        if (key == "sensitivity")  mouseSensitivity = value;
        else if (key == "volume")  masterVolume = value;
        else if (key == "fov") fovDegrees = value;
        else if (key == "net_route" && value >= 0.0f && value < ROUTE_COUNT) netRoute = (unsigned char)value;
        else if (key == "display_mode" && value >= 0.0f && value < DISPLAY_COUNT) displayMode = (unsigned char)value;
        else if (key == "firing_error") firingError = (value != 0.0f);
        else if (key == "graphics_mode" && value >= 0.0f && value < GRAPHICS_COUNT) graphicsMode = (unsigned char)value;
        else
        {
            for (int i = 0; i < STAT_COUNT; ++i)
                if (key == STAT_KEYS[i] && value >= 0.0f && value < MODE_COUNT)
                    statMode[i] = (unsigned char)value;
        }
    }
    Debug::Log("[Settings] settings.txt を読み込みました");
}

void GameSettings::Save() const
{
    std::ofstream fs(SettingsPath());
    if (!fs) { Debug::Log("[Settings] 保存に失敗しました"); return; }
    fs << "sensitivity " << mouseSensitivity << "\n";
    fs << "volume " << masterVolume << "\n";
    fs << "fov " << fovDegrees << "\n";
    for (int i = 0; i < STAT_COUNT; ++i)
        fs << STAT_KEYS[i] << " " << (int)statMode[i] << "\n";
    fs << "net_route " << (int)netRoute << "\n";
    fs << "display_mode " << (int)displayMode << "\n";
    fs << "firing_error " << (int)firingError << "\n";
    fs << "graphics_mode " << (int)graphicsMode << "\n";
}