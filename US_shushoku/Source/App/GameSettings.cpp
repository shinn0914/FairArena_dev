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
        else if (key == "netstats") showNetStats = (value != 0.0f);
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
    fs << "netstats " << (showNetStats ? 1 : 0) << "\n";
}