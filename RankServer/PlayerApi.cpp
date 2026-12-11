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
#include "Net/Packets.h"
#include "Net/ReplayFile.h"
#include "ReplayDb.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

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

    // ---- 戦績とリプレイ（R2b）----

    /// @brief 番号（数字だけ、1以上）。読めなければ -1
    int64_t ParseId(const std::string& s)
    {
        if (s.empty() || s.size() > 18) return -1;
        int64_t v = 0;
        for (char ch : s)
        {
            if (ch < '0' || ch > '9') return -1;
            v = v * 10 + (ch - '0');
        }
        return v > 0 ? v : -1;
    }

    /// @brief 自分（team）から見た結果
    const char* ResultName(int64_t endReason, int64_t winnerTeam, int64_t team)
    {
        if (endReason == END_VOID) return "void";        // 段1で打ち切り（勝ち負けなし、B2d-1）
        if (winnerTeam == MATCH_DRAW) return "draw";
        if (winnerTeam == WINNER_NONE) return "none";    // 結果を出さずに閉じた
        return winnerTeam == team ? "win" : "lose";
    }

    const char* EndName(int64_t endReason)
    {
        switch (endReason)
        {
        case END_SCORE:  return "score";
        case END_GRACE:  return "grace";
        case END_OUT:    return "out";
        case END_CLOSED: return "closed";
        case END_VOID:   return "void";
        default:         return "other";
        }
    }

    const char* OutcomeName(int64_t outcome)
    {
        switch (outcome)
        {
        case OUTCOME_PLAYED:  return "played";
        case OUTCOME_DROPPED: return "dropped";
        case OUTCOME_OUT:     return "out";
        case OUTCOME_KICKED:  return "kicked";
        case OUTCOME_LEFT:    return "left";
        default:              return "other";
        }
    }

    /// @brief 列の数（NULL は null。版5までのゲームサーバーの試合は成績が無い）
    json Num(const Stmt& st, int col)
    {
        return st.IsNull(col) ? json(nullptr) : json(st.Int64(col));
    }

    /// @brief チームごとの取ったラウンド（BYTEA の4バイト）
    json TeamRounds(const std::vector<uint8_t>& b)
    {
        json a = json::array();
        for (uint8_t v : b) a.push_back((int)v);
        return a;
    }

    /// @brief その試合にいたアカウントか。いなければ、ほかの人の試合があることも見せないよう 404 にする（R-4a）
    bool PlayedIn(Db& db, int64_t accountId, int64_t matchId)
    {
        Stmt st = db.Prepare("SELECT 1 FROM matches m JOIN lineup_seats l ON l.session_id = m.session_id AND l.port = m.port "
            "WHERE m.id = ? AND l.account_id = ?");
        st.Bind(1, matchId).Bind(2, accountId);
        return st.Step();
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

    // 戦績（R2b、H-1a）：自分のいた試合を新しい順に。ゲストの試合は載らない（H-2a）。
    // before＝この番号より古い物から（次のページ）、limit は 50 まで（既定 20）
    svr.Get(api + "/matches", [c](const httplib::Request& req, httplib::Response& res) {
        const auto a = RequirePlayer(c, req, res);
        if (!a) return;
        const int64_t before = req.has_param("before") ? ParseId(req.get_param_value("before")) : INT64_MAX;
        int64_t limit = req.has_param("limit") ? ParseId(req.get_param_value("limit")) : 20;
        if (before <= 0 || limit <= 0) { SendJson(res, 400, { { "error", "bad_request" } }); return; }
        if (limit > 50) limit = 50;
        Stmt st = c->reader->Get().Prepare(
            "SELECT m.id, m.started_at, m.ended_at, m.mode, m.map, m.end_reason, m.winner_team, m.rounds, m.team_rounds, l.team, "
            "p.outcome, p.kills, p.deaths, p.damage, p.assists, p.first_kills, p.hits, p.head_hits, p.fired, p.rounds_in, "
            "CASE WHEN r.match_id IS NOT NULL AND r.deleted_at IS NULL THEN 1 ELSE 0 END "
            "FROM lineup_seats l JOIN matches m ON m.session_id = l.session_id AND m.port = l.port "
            "LEFT JOIN match_players p ON p.match_id = m.id AND p.seat = l.seat "
            "LEFT JOIN replays r ON r.match_id = m.id "
            "WHERE l.account_id = ? AND m.id < ? ORDER BY m.id DESC LIMIT ?");
        st.Bind(1, a->accountId).Bind(2, before).Bind(3, limit);
        json items = json::array();
        while (st.Step())
        {
            const json me = { { "outcome", st.IsNull(10) ? json(nullptr) : json(OutcomeName(st.Int64(10))) },
                { "kills", Num(st, 11) }, { "deaths", Num(st, 12) }, { "damage", Num(st, 13) }, { "assists", Num(st, 14) },
                { "first_kills", Num(st, 15) }, { "hits", Num(st, 16) }, { "head_hits", Num(st, 17) }, { "fired", Num(st, 18) },
                { "rounds_in", Num(st, 19) } };
            items.push_back({ { "id", st.Int64(0) }, { "started_at", st.Int64(1) }, { "ended_at", st.Int64(2) },
                { "mode", ModeName((int)st.Int64(3)) }, { "map", st.Text(4) },
                { "result", ResultName(st.Int64(5), st.Int64(6), st.Int64(9)) }, { "rounds", st.Int64(7) },
                { "team_rounds", TeamRounds(st.Blob(8)) }, { "team", st.Int64(9) }, { "me", me }, { "replay", st.Int64(20) != 0 } });
        }
        SendJson(res, 200, { { "matches", items } });
        });

    // 試合の表（R2b）：その試合にいた人だけが見られる（R-4a）。アカウントの番号・回線・検知は出さない
    svr.Get(api + "/matches/:id", [c](const httplib::Request& req, httplib::Response& res) {
        const auto a = RequirePlayer(c, req, res);
        if (!a) return;
        const int64_t id = ParseId(req.path_params.at("id"));
        if (id <= 0) { SendJson(res, 400, { { "error", "bad_request" } }); return; }
        Db& db = c->reader->Get();
        if (!PlayedIn(db, a->accountId, id)) { SendJson(res, 404, { { "error", "not_found" } }); return; }
        Stmt m = db.Prepare("SELECT m.started_at, m.ended_at, m.mode, m.map, m.end_reason, m.winner_team, m.rounds, m.team_rounds, "
            "CASE WHEN r.match_id IS NOT NULL AND r.deleted_at IS NULL THEN r.bytes ELSE 0 END "
            "FROM matches m LEFT JOIN replays r ON r.match_id = m.id WHERE m.id = ?");
        m.Bind(1, id);
        if (!m.Step()) { SendJson(res, 404, { { "error", "not_found" } }); return; }
        Stmt st = db.Prepare("SELECT p.seat, p.team, p.flags, p.outcome, p.kills, p.deaths, p.damage, p.assists, p.first_kills, "
            "p.hits, p.head_hits, p.fired, p.rounds_in, p.rounds_survived, a.display_name, l.account_id "
            "FROM match_players p JOIN matches m ON m.id = p.match_id "
            "LEFT JOIN lineup_seats l ON l.session_id = m.session_id AND l.port = m.port AND l.seat = p.seat "
            "LEFT JOIN accounts a ON a.id = l.account_id AND a.deleted_at IS NULL "
            "WHERE m.id = ? ORDER BY p.seat");
        st.Bind(1, id);
        json players = json::array();
        int64_t myTeam = -1;
        while (st.Step())
        {
            const bool mine = !st.IsNull(15) && st.Int64(15) == a->accountId;
            if (mine) myTeam = st.Int64(1);
            players.push_back({ { "seat", st.Int64(0) }, { "team", st.Int64(1) },
                { "name", st.IsNull(14) ? json(nullptr) : json(st.Text(14)) }, { "guest", st.IsNull(15) },
                { "bot", (st.Int64(2) & SEAT_BOT) != 0 }, { "me", mine }, { "outcome", OutcomeName(st.Int64(3)) },
                { "kills", st.Int64(4) }, { "deaths", st.Int64(5) }, { "damage", Num(st, 6) }, { "assists", Num(st, 7) },
                { "first_kills", Num(st, 8) }, { "hits", Num(st, 9) }, { "head_hits", Num(st, 10) }, { "fired", Num(st, 11) },
                { "rounds_in", Num(st, 12) }, { "rounds_survived", Num(st, 13) } });
        }
        const int64_t replayBytes = m.Int64(8);
        SendJson(res, 200, { { "id", id }, { "started_at", m.Int64(0) }, { "ended_at", m.Int64(1) },
            { "mode", ModeName((int)m.Int64(2)) }, { "map", m.Text(3) }, { "end", EndName(m.Int64(4)) },
            { "result", ResultName(m.Int64(4), m.Int64(5), myTeam) }, { "rounds", m.Int64(6) }, { "team_rounds", TeamRounds(m.Blob(7)) },
            { "replay", { { "available", replayBytes > 0 }, { "bytes", replayBytes } } }, { "players", players } });
        });

    // リプレイを落とす（R2b）：その試合にいた人だけ（R-4a）。置き場所のファイルを、DB の大きさと指紋で確かめてから返す（検知の記録は抜く。R3c）
    svr.Get(api + "/replays/:id", [c](const httplib::Request& req, httplib::Response& res) {
        const auto a = RequirePlayer(c, req, res);
        if (!a) return;
        const int64_t id = ParseId(req.path_params.at("id"));
        if (id <= 0) { SendJson(res, 400, { { "error", "bad_request" } }); return; }
        Db& db = c->reader->Get();
        if (!PlayedIn(db, a->accountId, id)) { SendJson(res, 404, { { "error", "not_found" } }); return; }
        ReplayDb::ReplayRow rp;
        if (c->replayDir.empty() || !ReplayDb::Load(db, id, rp) || rp.deletedAt != 0)
        {
            SendJson(res, 404, { { "error", "replay_gone" } });   // 書かなかった・期限で消した
            return;
        }
        std::ifstream in(std::filesystem::path(c->replayDir) / rp.file, std::ios::binary);
        if (!in) { SendJson(res, 404, { { "error", "replay_gone" } }); return; }
        std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const Crypto::Bytes sha = Crypto::Sha256(data);
        if ((int64_t)data.size() != rp.bytes || sha != rp.sha256)
        {
            std::printf("[Rank] リプレイの中身が DB と合いません（試合 %lld、%s）\n", (long long)id, rp.file.c_str());
            SendJson(res, 500, { { "error", "replay_corrupt" } });
            return;
        }
        // プレイヤーには検知の記録を抜いた版を渡す（R3c）。検知は管理者だけが見る
        std::string sent;
        if (!Replay::ForPlayers(data, sent))
        {
            std::printf("[Rank] リプレイの形が読めません（試合 %lld、%s）\n", (long long)id, rp.file.c_str());
            SendJson(res, 500, { { "error", "replay_corrupt" } });
            return;
        }
        res.set_header("Content-Disposition", "attachment; filename=\"" + rp.file + "\"");
        res.set_header("X-Replay-Sha256", Crypto::ToHex(Crypto::Sha256(sent)));   // 渡す中身の指紋
        res.set_content(std::move(sent), "application/octet-stream");
        });
}