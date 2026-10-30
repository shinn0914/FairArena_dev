/**
 * @file SessionStore.cpp
 * @brief SessionStore の実装。書式は "キー 値" の1行1項目。
 */
#include "Network/SessionStore.h"
#include "App/Debug.h"
#include <Windows.h>
#include <fstream>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <limits>

namespace
{
    std::string g_profile;

    /// @brief exe と同じフォルダの session[_profile].txt を返す。
    ///        カレントディレクトリは VS 実行と直接起動で異なるので使わない。
    std::wstring StorePath()
    {
        wchar_t buf[MAX_PATH]{};
        GetModuleFileNameW(nullptr, buf, MAX_PATH);

        std::wstring path(buf);
        size_t slash = path.find_last_of(L"\\/");
        if (slash != std::wstring::npos) path.resize(slash + 1);

        std::wstring name = L"session";
        if (!g_profile.empty())
            name += L"_" + std::wstring(g_profile.begin(), g_profile.end());
        return path + name + L".txt";
    }
}

void SessionStore::SetProfile(const std::string& profile)
{
    g_profile = profile;
}

void SessionStore::Save(uint64_t sessionID, const uint8_t* token, const std::string& gameHost, uint16_t gamePort)
{
    std::ofstream fs(StorePath());
    if (!fs) { Debug::Log("[SessionStore] 保存に失敗しました"); return; }

    fs << "session " << sessionID << "\n";
    fs << "token " << SessionTokenToHex(token) << "\n";   // 16進64文字（版3までは10進の64bit）
    fs << "ip " << gameHost << "\n";     // ロビーではなく、繋いでいたゲームサーバーの住所
    fs << "port " << gamePort << "\n";
    // プロセスをまたぐので壁時計を使う。steady_clock は再起動で基準が変わる
    fs << "time " << (long long)std::time(nullptr) << "\n";
}

void SessionStore::Clear()
{
    _wremove(StorePath().c_str());
}

void SessionStore::Touch()
{
    uint64_t    sid = 0;
    uint8_t     tok[SESSION_TOKEN_BYTES] = {};
    std::string ip;
    uint16_t    port = 0;
    // 古さで消されないよう上限を最大にして読み、同じ鍵で書き直す（時刻だけが新しくなる）
    if (Load(sid, tok, ip, port, (std::numeric_limits<int>::max)()))
        Save(sid, tok, ip, port);
}

bool SessionStore::Load(uint64_t& sessionID, uint8_t* token, std::string& gameHost,
    uint16_t& gamePort, int maxAgeSec)
{
    std::ifstream fs(StorePath());
    if (!fs) return false;

    uint64_t    sid = 0;
    std::string tokHex;
    std::string ip;
    unsigned    port = 0;    // 65535 を超える壊れた値を見分けるため、いったん unsigned で読む
    long long   saved = 0;

    std::string key;
    while (fs >> key)
    {
        if (key == "session")    fs >> sid;
        else if (key == "token") fs >> tokHex;
        else if (key == "ip")    fs >> ip;
        else if (key == "port")  fs >> port;
        else if (key == "time")  fs >> saved;
        else { std::string skip; fs >> skip; }
    }

    if (sid == 0 || tokHex.empty() || ip.empty()) return false;
    uint8_t tok[SESSION_TOKEN_BYTES] = {};
    if (!SessionTokenFromHex(tokHex, tok))
    {
        // 版3までの10進の鍵。今のサーバーでは戻れないので消す
        Clear();
        return false;
    }
    if (port == 0 || port > 0xFFFF)
    {
        // port が無いのは版2より前の記録。その試合にはもう戻れないので消す
        Clear();
        return false;
    }

    long long age = (long long)std::time(nullptr) - saved;
    if (age < 0 || age > maxAgeSec)
    {
        // 古い記録は使わない。残すと毎回の起動で無駄に復帰を試みる
        Clear();
        return false;
    }

    sessionID = sid;
    std::memcpy(token, tok, SESSION_TOKEN_BYTES);
    gameHost = ip;
    gamePort = (uint16_t)port;
    return true;
}