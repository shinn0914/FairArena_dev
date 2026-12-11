/**
 * @file PlayerAccount.cpp
 * @brief PlayerAccount の実装（B2b）。
 */
#include "Network/PlayerAccount.h"
#include "UI/UiText.h"
#include "App/Debug.h"
#include "nlohmann/json.hpp"
#include "Net/JoinTicket.h"   // 参加券の大きさ（B2c）
#include <Windows.h>
#include <winhttp.h>    // つながらなかったわけ（ERROR_WINHTTP_*）を言葉にする
#include <wincrypt.h>   // DPAPI（CryptProtectData）
#include <fstream>
#include <iterator>
#pragma comment(lib, "crypt32.lib")

using json = nlohmann::json;

namespace
{
    constexpr const char* API = "/api";
    /// @brief login.dat を DPAPI で包むときの追加の鍵（同じユーザーで動くほかのアプリが戻そうとしても、これが無ければ戻せない）
    const char LOGIN_ENTROPY[] = "FAIR ARENA login v1";

    std::string g_profile;   ///< --profile（同じ PC で2つ起動したとき、保存先を分ける）

    /// @brief exe と同じフォルダの login[_profile].dat（settings.txt・session.txt と同じ置き方）
    std::wstring LoginPath()
    {
        wchar_t buf[MAX_PATH]{};
        GetModuleFileNameW(nullptr, buf, MAX_PATH);
        std::wstring path(buf);
        const size_t slash = path.find_last_of(L"\\/");
        if (slash != std::wstring::npos) path.resize(slash + 1);
        std::wstring name = L"login";
        if (!g_profile.empty()) name += L"_" + std::wstring(g_profile.begin(), g_profile.end());
        return path + name + L".dat";
    }

    /// @brief トークンと表示名を DPAPI で包んで書く（その PC の、その Windows のユーザーだけが戻せる）
    void SaveLogin(const std::string& token, const std::string& name)
    {
        std::string plain = "token " + token + "\nname " + name + "\n";
        DATA_BLOB in{ (DWORD)plain.size(), (BYTE*)plain.data() };
        DATA_BLOB entropy{ (DWORD)(sizeof(LOGIN_ENTROPY) - 1), (BYTE*)LOGIN_ENTROPY };
        DATA_BLOB out{};
        const BOOL ok = CryptProtectData(&in, L"FAIR ARENA login", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
        SecureZeroMemory(plain.data(), plain.size());
        if (!ok) { Debug::Log("[Account] could not protect the saved login"); return; }
        std::ofstream fs(LoginPath(), std::ios::binary | std::ios::trunc);
        if (fs) fs.write((const char*)out.pbData, out.cbData);
        else Debug::Log("[Account] could not write login.dat");
        LocalFree(out.pbData);
    }

    /// @brief 保存したログインを読む。無い・壊れている・ほかのユーザーや PC の物なら false
    bool LoadLogin(std::string& token, std::string& name)
    {
        std::ifstream fs(LoginPath(), std::ios::binary);
        if (!fs) return false;
        std::string data((std::istreambuf_iterator<char>(fs)), std::istreambuf_iterator<char>());
        if (data.empty() || data.size() > 4096) return false;
        DATA_BLOB in{ (DWORD)data.size(), (BYTE*)data.data() };
        DATA_BLOB entropy{ (DWORD)(sizeof(LOGIN_ENTROPY) - 1), (BYTE*)LOGIN_ENTROPY };
        DATA_BLOB out{};
        if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return false;
        std::string plain((const char*)out.pbData, out.cbData);
        SecureZeroMemory(out.pbData, out.cbData);
        LocalFree(out.pbData);
        size_t pos = 0;
        while (pos < plain.size())
        {
            size_t end = plain.find('\n', pos);
            if (end == std::string::npos) end = plain.size();
            if (plain.compare(pos, 6, "token ") == 0) token = plain.substr(pos + 6, end - pos - 6);
            else if (plain.compare(pos, 5, "name ") == 0) name = plain.substr(pos + 5, end - pos - 5);
            pos = end + 1;
        }
        SecureZeroMemory(plain.data(), plain.size());
        return token.size() == 64;
    }

    void DeleteLogin()
    {
        _wremove(LoginPath().c_str());
    }

    /// @brief JSON の中の文字の値。無い・文字でなければ空
    std::string Str(const json& j, const char* key)
    {
        const auto it = j.find(key);
        return (it != j.end() && it->is_string()) ? it->get<std::string>() : std::string();
    }

    /// @brief JSON の中の整数。無い・整数でなければ 0
    int64_t Int(const json& j, const char* key)
    {
        const auto it = j.find(key);
        return (it != j.end() && it->is_number_integer()) ? it->get<int64_t>() : 0;
    }

    /// @brief 返事の error（サーバーが返す失敗の名前）。無ければ空
    std::string ErrorCode(const json& j)
    {
        return j.is_object() ? Str(j, "error") : std::string();
    }

    /// @brief ミリ秒を、切り上げた分・時間にする（「あと 0 分」と出さない）
    int64_t CeilDiv(int64_t ms, int64_t unit)
    {
        return ms <= 0 ? 1 : (ms + unit - 1) / unit;
    }

    /// @brief 16進の文字列をバイトにする。形が違えば空
    std::vector<uint8_t> FromHex(const std::string& hex)
    {
        std::vector<uint8_t> out;
        if (hex.size() % 2 != 0) return out;
        auto nibble = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        for (size_t i = 0; i < hex.size(); i += 2)
        {
            const int hi = nibble(hex[i]), lo = nibble(hex[i + 1]);
            if (hi < 0 || lo < 0) return std::vector<uint8_t>();
            out.push_back((uint8_t)(hi * 16 + lo));
        }
        return out;
    }

    /// @brief つながらなかったわけ（WinHTTP の番号と証明書の旗）を言葉にする
    std::string ConnectError(const PlayerApiClient::Response& r, bool local)
    {
        switch (r.winError)
        {
        case ERROR_WINHTTP_NAME_NOT_RESOLVED: return UiText::ACC_NET_NAME;
        case ERROR_WINHTTP_CANNOT_CONNECT:    return local ? UiText::ACC_NET_LOCAL : UiText::ACC_NET_CONNECT;
        case ERROR_WINHTTP_TIMEOUT:           return UiText::ACC_NET_TIMEOUT;
        case ERROR_WINHTTP_SECURE_FAILURE:
            if (r.certFlags & WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CA) return UiText::ACC_NET_CERT_CA;
            if (r.certFlags & WINHTTP_CALLBACK_STATUS_FLAG_CERT_DATE_INVALID) return UiText::ACC_NET_CERT_DATE;
            return UiText::ACC_NET_CERT;
        case ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR:
        case ERROR_WINHTTP_BAD_AUTO_PROXY_SCRIPT:
        case ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT:
            return UiText::ACC_NET_PROXY;
        default:
            return UiText::AccNetOther((unsigned)r.winError);
        }
    }
}

PlayerAccount& PlayerAccount::Get()
{
    static PlayerAccount instance;
    return instance;
}

void PlayerAccount::Start(const std::string& serverIp, const std::string& profile)
{
    g_profile = profile;
    local = PlayerApiClient::IsLocal(serverIp);
    PlayerApiClient::Get().Start(serverIp);

    std::string savedToken, savedName;
    if (LoadLogin(savedToken, savedName))
    {
        // 保存したログイン。表示名は前の値をすぐ出し、トークンがまだ使えるかを /api/me で確かめる
        token = savedToken;
        displayName = savedName;
        remembered = true;
        Debug::Log("[Account] found a saved login; checking it");
        RefreshMe(0.0f);
    }
}

void PlayerAccount::Stop()
{
    PlayerApiClient::Get().Stop();
}

void PlayerAccount::RefreshMe(float minIntervalSec)
{
    if (token.empty() || meTicket != 0) return;   // ログインしていない・取り直し中
    const uint64_t now = GetTickCount64();
    if (lastMeMs != 0 && now - lastMeMs < (uint64_t)(minIntervalSec * 1000.0f)) return;
    lastMeMs = now;
    meTicket = Send(Op::Me, "GET", "/me", "");
}

std::string PlayerAccount::TakeNotice()
{
    std::string s;
    s.swap(notice);
    return s;
}

uint32_t PlayerAccount::Send(Op op, const char* method, const char* path, const std::string& body, bool remember)
{
    // ログイン前の頼み（ログイン・登録・復旧）にはトークンを付けない
    const bool withToken = !(op == Op::Login || op == Op::Register || op == Op::Recover);
    const uint32_t id = PlayerApiClient::Get().Send(method, std::string(API) + path, body, withToken ? token : std::string());
    PendingOp p;
    p.op = op;
    p.token = token;
    p.remember = remember;
    pending[id] = p;
    return id;
}

uint32_t PlayerAccount::Login(const std::string& loginId, const std::string& password, bool remember)
{
    const json body = { { "login_id", loginId }, { "password", password }, { "remember", remember } };
    return Send(Op::Login, "POST", "/login", body.dump(), remember);
}

uint32_t PlayerAccount::Register(const std::string& loginId, const std::string& password, const std::string& name)
{
    const json body = { { "login_id", loginId }, { "password", password }, { "display_name", name } };
    return Send(Op::Register, "POST", "/register", body.dump());
}

uint32_t PlayerAccount::Recover(const std::string& loginId, const std::string& code, const std::string& newPassword)
{
    const json body = { { "login_id", loginId }, { "recovery_code", code }, { "new_password", newPassword } };
    return Send(Op::Recover, "POST", "/recover", body.dump());
}

uint32_t PlayerAccount::ChangeDisplayName(const std::string& name)
{
    const json body = { { "display_name", name } };
    return Send(Op::Rename, "POST", "/me/display-name", body.dump());
}

uint32_t PlayerAccount::Delete(const std::string& password)
{
    const json body = { { "password", password } };
    return Send(Op::Delete, "POST", "/me/delete", body.dump());
}

uint32_t PlayerAccount::RequestJoinTicket(GameMode mode)
{
    const char* name = mode == GameMode::Team ? "2v2" : mode == GameMode::FreeForAll ? "ffa4" : "1v1";
    const json body = { { "mode", name } };
    return Send(Op::Ticket, "POST", "/join-ticket", body.dump());
}

uint32_t PlayerAccount::ListMatches(int64_t before)
{
    std::string path = "/matches?limit=20";
    if (before > 0) path += "&before=" + std::to_string(before);
    return Send(Op::Matches, "GET", path.c_str(), "");
}

uint32_t PlayerAccount::LoadMatch(int64_t id)
{
    const std::string path = "/matches/" + std::to_string(id);
    return Send(Op::Match, "GET", path.c_str(), "");
}

uint32_t PlayerAccount::DownloadReplay(int64_t id)
{
    const std::string path = "/replays/" + std::to_string(id);
    return Send(Op::Replay, "GET", path.c_str(), "");
}

void PlayerAccount::Logout()
{
    if (token.empty()) return;
    Send(Op::Logout, "POST", "/logout", "");   // サーバーのトークンの記録を消す（返事は待たない）
    ClearLogin();
    notice = UiText::ACC_NOTICE_LOGGED_OUT;
}

bool PlayerAccount::TakeResult(uint32_t ticket, Result& out)
{
    const auto it = done.find(ticket);
    if (it == done.end()) return false;
    out = it->second;
    done.erase(it);
    return true;
}

void PlayerAccount::Finish(uint32_t id, const Result& r)
{
    done[id] = r;
    // 画面が閉じて取り出されなかった結果は、古い順に捨てる
    while (done.size() > 16) done.erase(done.begin());
}

void PlayerAccount::ClearLogin()
{
    token.clear();
    displayName.clear();
    remembered = false;
    hasMe = false;
    season.clear();
    for (ModeInfo& m : modes) m = ModeInfo{};
    meTicket = 0;
    lastMeMs = 0;
    DeleteLogin();
}

std::string PlayerAccount::ErrorText(const PlayerApiClient::Response& r, Op op) const
{
    if (r.status == 0) return ConnectError(r, local);
    const json j = json::parse(r.body, nullptr, false);
    const std::string e = ErrorCode(j);
    if (e == "login_failed")
        return op == Op::Delete ? UiText::ACC_ERR_WRONG_PASSWORD : op == Op::Recover ? UiText::ACC_ERR_RECOVER : UiText::ACC_ERR_LOGIN;
    if (e == "locked") return UiText::AccLocked(CeilDiv(Int(j, "retry_after_ms"), 60 * 1000));
    if (e == "too_soon") return UiText::AccTooSoon(CeilDiv(Int(j, "retry_after_ms"), 60 * 60 * 1000));
    if (e == "invalid_login_id") return UiText::ACC_ERR_LOGIN_ID_RULE;
    if (e == "invalid_display_name") return UiText::ACC_ERR_NAME_RULE;
    if (e == "invalid_password") return UiText::ACC_ERR_PASSWORD_RULE;
    if (e == "login_id_taken") return UiText::ACC_ERR_LOGIN_ID_TAKEN;
    if (e == "display_name_taken") return UiText::ACC_ERR_NAME_TAKEN;
    if (e == "unauthorized") return UiText::ACC_ERR_SESSION;
    if (e == "logged_in_elsewhere") return UiText::ACC_ERR_ELSEWHERE;
    if (e == "in_match") return UiText::TICKET_IN_MATCH;
    if (e == "tickets_off") return UiText::TICKET_OFF;
    if (r.status == 429) return UiText::ACC_ERR_TOO_MANY;   // nginx の回数制限（本文は JSON でなく HTML）
    if (e == "busy" || r.status == 502 || r.status == 503) return UiText::ACC_ERR_BUSY;
    return UiText::AccErrHttp(r.status);
}

void PlayerAccount::Update()
{
    static const char* const OP_NAMES[] = { "me", "login", "register", "recover", "display-name", "delete", "logout", "join-ticket",
        "matches", "match", "replay" };
    PlayerApiClient::Response r;
    while (PlayerApiClient::Get().Poll(r))
    {
        const auto it = pending.find(r.id);
        if (it == pending.end()) continue;
        const PendingOp p = it->second;
        pending.erase(it);
        // 本文・トークン・パスワードはログに出さない
        Debug::Log(std::string("[Account] ") + OP_NAMES[(int)p.op] + " -> " +
            (r.status != 0 ? std::to_string(r.status) : "no connection (WinHTTP " + std::to_string(r.winError) + ")"));

        const json j = json::parse(r.body, nullptr, false);
        const bool ok = r.status >= 200 && r.status < 300 && j.is_object();
        const std::string code = ErrorCode(j);
        const bool elsewhere = (code == "logged_in_elsewhere");   // 別の場所でログインした（ログインは1か所だけ。B2c）
        const bool expired = (p.token == token && !token.empty() && (code == "unauthorized" || elsewhere));
        Result res;
        switch (p.op)
        {
        case Op::Me:
            if (r.id == meTicket) meTicket = 0;
            if (p.token != token || token.empty()) break;   // 頼んだ後にログインし直した・ログアウトした
            if (ok)
            {
                // 表示名はほかの PC で変えたかもしれないので、サーバーの値に合わせる
                const std::string name = Str(j, "display_name");
                if (!name.empty() && name != displayName)
                {
                    displayName = name;
                    if (remembered) SaveLogin(token, displayName);
                }
                season = Str(j, "season");
                for (ModeInfo& m : modes) m = ModeInfo{};
                const auto ms = j.find("modes");
                if (ms != j.end() && ms->is_array())
                {
                    for (const json& m : *ms)
                    {
                        if (!m.is_object()) continue;
                        const std::string id = Str(m, "mode");
                        const int i = id == "1v1" ? 0 : id == "2v2" ? 1 : id == "ffa4" ? 2 : -1;
                        if (i < 0) continue;
                        modes[i].matches = Int(m, "matches");
                        modes[i].wins = Int(m, "wins");
                        modes[i].placementsLeft = Int(m, "placements_left");
                        const auto t = m.find("tier");
                        if (t != m.end() && t->is_object())
                        {
                            modes[i].tier = Str(*t, "name");
                            modes[i].division = (int)Int(*t, "division");
                        }
                    }
                }
                hasMe = true;
            }
            else if (r.status == 401)
            {
                ClearLogin();   // 期限切れ・ほかで復旧した・削除した・別の場所でログインした
                notice = elsewhere ? UiText::ACC_ERR_ELSEWHERE : UiText::ACC_ERR_SESSION;
            }
            break;   // つながらないときは今の表示のまま（タイトルに戻るたびに取り直す）

        case Op::Login:
            if (ok && Str(j, "token").size() == 64)
            {
                token = Str(j, "token");
                displayName = Str(j, "display_name");
                remembered = p.remember;
                hasMe = false;
                lastMeMs = 0;
                meTicket = 0;
                if (remembered) SaveLogin(token, displayName);
                else DeleteLogin();
                RefreshMe(0.0f);
                res.ok = true;
            }
            else res.message = ErrorText(r, p.op);
            break;

        case Op::Register:
        case Op::Recover:
            if (ok && !Str(j, "recovery_code").empty())
            {
                res.ok = true;
                res.recoveryCode = Str(j, "recovery_code");
            }
            else res.message = ErrorText(r, p.op);
            break;

        case Op::Rename:
            if (ok && p.token == token)
            {
                displayName = Str(j, "display_name");
                if (remembered) SaveLogin(token, displayName);
                res.ok = true;
                res.message = UiText::ACC_RENAMED;
            }
            else res.message = ErrorText(r, p.op);
            break;

        case Op::Delete:
            if (ok && p.token == token)
            {
                ClearLogin();
                notice = UiText::ACC_NOTICE_DELETED;
                res.ok = true;
            }
            else res.message = ErrorText(r, p.op);
            break;

        case Op::Logout:
            break;   // 手元はもうログアウトしている

        case Op::Ticket:
            // 参加券（B2c）。中身は読まず、大きさだけ確かめて JoinQueue の後ろに付ける
            if (ok)
            {
                res.ticket = FromHex(Str(j, "ticket"));
                res.ok = res.ticket.size() == sizeof(JoinTicket);
                if (!res.ok) { res.ticket.clear(); res.message = UiText::AccErrHttp(r.status); }
            }
            else
            {
                res.inMatch = (ErrorCode(j) == "in_match");
                res.message = ErrorText(r, p.op);
            }
            break;

        case Op::Matches:
        case Op::Match:
            // 戦績（R3a）。中身は画面が MatchRecords で読む
            if (ok && p.token == token)
            {
                res.ok = true;
                res.body = r.body;
            }
            else res.message = ErrorText(r, p.op);
            break;

        case Op::Replay:
            // リプレイ（R3b）。本文は JSON ではなくファイルの中身。形は画面が ReplayData で確かめる
            if (r.status == 200 && p.token == token && !r.body.empty())
            {
                res.ok = true;
                res.body = r.body;
            }
            else res.message = (code == "replay_gone") ? std::string(UiText::REP_GONE) : ErrorText(r, p.op);
            break;
        }
        if (expired && p.op != Op::Me)
        {
            ClearLogin();
            notice = elsewhere ? UiText::ACC_ERR_ELSEWHERE : UiText::ACC_ERR_SESSION;
        }
        if (p.op != Op::Me && p.op != Op::Logout) Finish(r.id, res);
    }
}