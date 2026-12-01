/**
 * @file PlayerApi.cpp
 * @brief プレイヤーのアカウントの API の道（B2a）。
 */
#include "PlayerApi.h"
#include "LineupDb.h"
#include "PlayerAuth.h"
#include "Net/JoinTicket.h"
#include "httplib.h"
#include "nlohmann/json.hpp"

using json = nlohmann::json;

namespace
{
    void SendJson(httplib::Response& res, int status, const json& body)
    {
        res.status = status;
        res.set_content(body.dump(), "application/json; charset=utf-8");
    }

    /// @brief JSON の中の文字の値。無い・文字でなければ空（型の違う値で例外にしない）
    std::string GetStr(const json& j, const char* key)
    {
        const auto it = j.find(key);
        return (it != j.end() && it->is_string()) ? it->get<std::string>() : std::string();
    }

    /// @brief JSON の中の true・false。無い・真偽でなければ false
    bool GetBool(const json& j, const char* key)
    {
        const auto it = j.find(key);
        return it != j.end() && it->is_boolean() && it->get<bool>();
    }

    /// @brief 要求した人の IP（nginx が X-Real-IP に入れて渡す。HttpApi.cpp と同じ）
    std::string ClientIp(const httplib::Request& req)
    {
        const std::string ip = req.get_header_value("X-Real-IP");
        return ip.empty() ? req.remote_addr : ip;
    }

    /// @brief Authorization: Bearer のトークン。無ければ空
    std::string BearerToken(const httplib::Request& req)
    {
        const std::string authz = req.get_header_value("Authorization");
        const std::string bearer = "Bearer ";
        return authz.rfind(bearer, 0) == 0 ? authz.substr(bearer.size()) : std::string();
    }

    /// @brief 本文を JSON の物として読む。JSON でなければ返事を書いて false
    bool ReadBody(const httplib::Request& req, httplib::Response& res, json& out)
    {
        if (req.get_header_value("Content-Type").rfind("application/json", 0) != 0)
        {
            SendJson(res, 415, { { "error", "json_only" } });
            return false;
        }
        out = json::parse(req.body, nullptr, false);
        if (out.is_discarded() || !out.is_object())
        {
            SendJson(res, 400, { { "error", "bad_request" } });
            return false;
        }
        return true;
    }

    /// @brief うまくいかなかった結果を返事にする。ID とパスワードのどちらが違ったかは返さない（login_failed）
    void SendError(httplib::Response& res, const PlayerAuth::Result& r)
    {
        using S = PlayerAuth::Status;
        switch (r.status)
        {
        case S::BadRequest:         SendJson(res, 400, { { "error", "bad_request" } }); break;
        case S::InvalidLoginId:     SendJson(res, 400, { { "error", "invalid_login_id" } }); break;
        case S::InvalidDisplayName: SendJson(res, 400, { { "error", "invalid_display_name" } }); break;
        case S::InvalidPassword:    SendJson(res, 400, { { "error", "invalid_password" } }); break;
        case S::LoginIdTaken:       SendJson(res, 409, { { "error", "login_id_taken" } }); break;
        case S::DisplayNameTaken:   SendJson(res, 409, { { "error", "display_name_taken" } }); break;
        case S::Locked:             SendJson(res, 429, { { "error", "locked" }, { "retry_after_ms", r.retryAfterMs } }); break;
        case S::TooSoon:            SendJson(res, 429, { { "error", "too_soon" }, { "retry_after_ms", r.retryAfterMs } }); break;
        case S::Busy:               SendJson(res, 503, { { "error", "busy" } }); break;
        case S::Unauthorized:       SendJson(res, 401, { { "error", "unauthorized" } }); break;
        default:                    SendJson(res, 401, { { "error", "login_failed" } }); break;
        }
    }

    /// @brief ログインしているプレイヤー。していなければ 401 を書いて空。
    ///        別の場所でログインして置き換えられたトークンは logged_in_elsewhere（クライアントが理由を出す。B2c）
    std::optional<PlayerAuth::Auth> RequirePlayer(const HttpApi::Context* c, const httplib::Request& req, httplib::Response& res)
    {
        bool replaced = false;
        auto a = PlayerAuth::Authenticate(*c->worker, *c->reader, BearerToken(req), NowMs(), &replaced);
        if (!a) SendJson(res, 401, { { "error", replaced ? "logged_in_elsewhere" : "unauthorized" } });
        return a;
    }

    const char* ModeName(int mode)
    {
        return mode == 0 ? "1v1" : (mode == 1 ? "2v2" : "ffa4");
    }

    /// @brief モードの名前から番号。知らない名前は -1
    int ModeFromName(const std::string& s)
    {
        return s == "1v1" ? 0 : s == "2v2" ? 1 : s == "ffa4" ? 2 : -1;
    }
}

void PlayerApi::Register(httplib::Server& svr, const HttpApi::Context& ctx)
{
    const HttpApi::Context* c = &ctx;
    const std::string api = PREFIX;

    // 登録：通ったら復旧コードを1回だけ返す（ログインは別に /api/login で）
    svr.Post(api + "/register", [c](const httplib::Request& req, httplib::Response& res) {
        json j;
        if (!ReadBody(req, res, j)) return;
        const auto r = PlayerAuth::Register(*c->worker, *c->reader, GetStr(j, "login_id"), GetStr(j, "password"),
            GetStr(j, "display_name"), NowMs());
        if (r.status != PlayerAuth::Status::Ok) { SendError(res, r); return; }
        SendJson(res, 201, { { "ok", true }, { "recovery_code", r.recoveryCode } });
        });

    // ログイン：通ったらトークン（保存するなら7日、しないなら12時間）
    svr.Post(api + "/login", [c](const httplib::Request& req, httplib::Response& res) {
        json j;
        if (!ReadBody(req, res, j)) return;
        const auto r = PlayerAuth::Login(*c->worker, *c->reader, GetStr(j, "login_id"), GetStr(j, "password"),
            GetBool(j, "remember"), ClientIp(req), NowMs());
        if (r.status != PlayerAuth::Status::Ok) { SendError(res, r); return; }
        SendJson(res, 200, { { "ok", true }, { "token", r.token }, { "expires_at", r.expiresAt }, { "display_name", r.displayName } });
        });

    // ログアウト：そのトークンの記録を消す（もう無いトークンでも ok を返す）
    svr.Post(api + "/logout", [c](const httplib::Request& req, httplib::Response& res) {
        PlayerAuth::Logout(*c->worker, BearerToken(req));
        SendJson(res, 200, { { "ok", true } });
        });

    // 自分の情報：表示名・今のシーズン・モードごとの試合数・勝ち・段位（判定中なら残りの試合数。数値は出さない）
    svr.Get(api + "/me", [c](const httplib::Request& req, httplib::Response& res) {
        const auto a = RequirePlayer(c, req, res);
        if (!a) return;
        const PlayerAuth::Me me = PlayerAuth::LoadMe(c->reader->Get(), a->accountId);
        json modes = json::array();
        for (const auto& m : me.modes)
        {
            json tier = nullptr;
            if (m.placementsLeft <= 0)
            {
                const auto t = PlayerAuth::TierOf(m.mu - 3.0 * m.sigma);
                tier = { { "name", t.name }, { "division", t.division } };
            }
            modes.push_back({ { "mode", ModeName(m.mode) }, { "matches", m.matches }, { "wins", m.wins },
                { "placements_left", m.placementsLeft }, { "tier", tier } });
        }
        SendJson(res, 200, { { "display_name", me.displayName }, { "created_at", me.createdAt }, { "season", me.season }, { "modes", modes } });
        });

    // 復旧：ログイン ID・復旧コード・新しいパスワード。通ったら新しい復旧コード（ログインは全部消える）
    svr.Post(api + "/recover", [c](const httplib::Request& req, httplib::Response& res) {
        json j;
        if (!ReadBody(req, res, j)) return;
        const auto r = PlayerAuth::Recover(*c->worker, *c->reader, GetStr(j, "login_id"), GetStr(j, "recovery_code"),
            GetStr(j, "new_password"), ClientIp(req), NowMs());
        if (r.status != PlayerAuth::Status::Ok) { SendError(res, r); return; }
        SendJson(res, 200, { { "ok", true }, { "recovery_code", r.recoveryCode } });
        });

    // 表示名を変える（1日に1回まで）
    svr.Post(api + "/me/display-name", [c](const httplib::Request& req, httplib::Response& res) {
        json j;
        if (!ReadBody(req, res, j)) return;
        const auto a = RequirePlayer(c, req, res);
        if (!a) return;
        const auto r = PlayerAuth::ChangeDisplayName(*c->worker, a->accountId, GetStr(j, "display_name"), NowMs());
        if (r.status != PlayerAuth::Status::Ok) { SendError(res, r); return; }
        SendJson(res, 200, { { "ok", true }, { "display_name", r.displayName } });
        });

    // 削除（パスワードで確かめる）
    svr.Post(api + "/me/delete", [c](const httplib::Request& req, httplib::Response& res) {
        json j;
        if (!ReadBody(req, res, j)) return;
        const auto a = RequirePlayer(c, req, res);
        if (!a) return;
        const auto r = PlayerAuth::Delete(*c->worker, *c->reader, a->accountId, GetStr(j, "password"), ClientIp(req), NowMs());
        if (r.status != PlayerAuth::Status::Ok) { SendError(res, r); return; }
        SendJson(res, 200, { { "ok", true } });
        });

    // 参加券（B2c）：並ぶたびにもらう一度きりの券。ランクサーバーが署名し、ロビーが公開鍵で確かめる。
    // 試合中（組んだまま終わっていない試合の席にいる）なら出さない（二重参加を防ぐ。クライアントは復帰を案内する）
    svr.Post(api + "/join-ticket", [c](const httplib::Request& req, httplib::Response& res) {
        json j;
        if (!ReadBody(req, res, j)) return;
        const auto a = RequirePlayer(c, req, res);
        if (!a) return;
        const int mode = ModeFromName(GetStr(j, "mode"));
        if (mode < 0) { SendJson(res, 400, { { "error", "bad_request" } }); return; }
        if (!c->ticketKey) { SendJson(res, 503, { { "error", "tickets_off" } }); return; }   // 鍵が無い（EC2 の用意の前）
        const int64_t now = NowMs();
        Db& rd = c->reader->Get();
        if (LineupDb::InMatch(rd, a->accountId, now)) { SendJson(res, 409, { { "error", "in_match" } }); return; }
        JoinTicket t;
        if (!PlayerAuth::MakeJoinTicket(rd, a->accountId, mode, now, t)) { SendJson(res, 401, { { "error", "unauthorized" } }); return; }
        SignJoinTicket(t, *c->ticketKey);
        SendJson(res, 200, { { "ok", true }, { "ticket", Crypto::ToHex((const uint8_t*)&t, sizeof(t)) },
            { "expires_in", JOIN_TICKET_LIFE_MS / 1000 } });
        });
}