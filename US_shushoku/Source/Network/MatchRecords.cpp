/**
 * @file MatchRecords.cpp
 * @brief 戦績の JSON を読む（R3a）。
 */
#include "Network/MatchRecords.h"
#include "UI/UiText.h"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <cstdio>
#include <ctime>

using json = nlohmann::json;

namespace
{
    /// @brief 数。無い・null・数でないときは fallback
    int64_t Num(const json& j, const char* key, int64_t fallback = -1)
    {
        const auto it = j.find(key);
        return (it != j.end() && it->is_number_integer()) ? it->get<int64_t>() : fallback;
    }

    std::string Str(const json& j, const char* key)
    {
        const auto it = j.find(key);
        return (it != j.end() && it->is_string()) ? it->get<std::string>() : std::string();
    }

    bool Bool(const json& j, const char* key)
    {
        const auto it = j.find(key);
        return it != j.end() && it->is_boolean() && it->get<bool>();
    }

    std::vector<int> Rounds(const json& j)
    {
        std::vector<int> out;
        const auto it = j.find("team_rounds");
        if (it != j.end() && it->is_array())
            for (const json& v : *it) out.push_back(v.is_number_integer() ? v.get<int>() : 0);
        return out;
    }
}

namespace MatchRecords
{
    bool ParseList(const std::string& body, std::vector<Item>& out)
    {
        const json j = json::parse(body, nullptr, false);
        if (!j.is_object()) return false;
        const auto list = j.find("matches");
        if (list == j.end() || !list->is_array()) return false;
        for (const json& m : *list)
        {
            if (!m.is_object()) continue;
            Item it;
            it.id = Num(m, "id", 0);
            it.endedAt = Num(m, "ended_at", 0);
            it.mode = Str(m, "mode");
            it.map = Str(m, "map");
            it.result = Str(m, "result");
            it.team = (int)Num(m, "team", 0);
            it.teamRounds = Rounds(m);
            it.replay = Bool(m, "replay");
            const auto me = m.find("me");
            if (me != m.end() && me->is_object())
            {
                it.kills = (int)Num(*me, "kills");
                it.deaths = (int)Num(*me, "deaths");
                it.damage = (int)Num(*me, "damage");
            }
            if (it.id > 0) out.push_back(it);
        }
        return true;
    }

    bool ParseDetail(const std::string& body, Detail& out)
    {
        const json j = json::parse(body, nullptr, false);
        if (!j.is_object() || Num(j, "id", 0) <= 0) return false;
        out = Detail{};
        out.id = Num(j, "id", 0);
        out.startedAt = Num(j, "started_at", 0);
        out.endedAt = Num(j, "ended_at", 0);
        out.mode = Str(j, "mode");
        out.map = Str(j, "map");
        out.end = Str(j, "end");
        out.result = Str(j, "result");
        out.rounds = (int)Num(j, "rounds", 0);
        out.teamRounds = Rounds(j);
        const auto rep = j.find("replay");
        if (rep != j.end() && rep->is_object())
        {
            out.replay = Bool(*rep, "available");
            out.replayBytes = Num(*rep, "bytes", 0);
        }
        const auto players = j.find("players");
        if (players != j.end() && players->is_array())
        {
            for (const json& p : *players)
            {
                if (!p.is_object()) continue;
                Seat s;
                s.seat = (int)Num(p, "seat", 0);
                s.team = (int)Num(p, "team", 0);
                s.name = Str(p, "name");
                s.guest = Bool(p, "guest");
                s.bot = Bool(p, "bot");
                s.me = Bool(p, "me");
                s.outcome = Str(p, "outcome");
                s.kills = (int)Num(p, "kills", 0);
                s.deaths = (int)Num(p, "deaths", 0);
                s.damage = (int)Num(p, "damage");
                s.assists = (int)Num(p, "assists");
                s.firstKills = (int)Num(p, "first_kills");
                s.hits = (int)Num(p, "hits");
                s.fired = (int)Num(p, "fired");
                out.seats.push_back(s);
            }
        }
        return true;
    }

    const char* ModeLabel(const std::string& mode)
    {
        if (mode == "2v2") return UiText::REC_MODE_TEAM;
        if (mode == "ffa4") return UiText::REC_MODE_FFA;
        return UiText::REC_MODE_DUEL;
    }

    const char* ResultLabel(const std::string& result)
    {
        if (result == "win") return UiText::REC_WIN;
        if (result == "lose") return UiText::REC_LOSE;
        if (result == "draw") return UiText::REC_DRAW;
        if (result == "void") return UiText::REC_VOID;
        return UiText::REC_NONE;
    }

    std::string ScoreText(const std::vector<int>& teamRounds, int myTeam)
    {
        if (myTeam < 0 || myTeam >= (int)teamRounds.size()) return std::string();
        int other = 0;
        for (int t = 0; t < (int)teamRounds.size(); ++t)
            if (t != myTeam) other = (std::max)(other, teamRounds[t]);
        return std::to_string(teamRounds[myTeam]) + " - " + std::to_string(other);
    }

    std::string DateText(int64_t unixMs)
    {
        const std::time_t t = (std::time_t)(unixMs / 1000);
        std::tm tm{};
        if (localtime_s(&tm, &t) != 0) return std::string();
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%d/%d %02d:%02d", tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
        return buf;
    }

    std::string LengthText(int64_t startedMs, int64_t endedMs)
    {
        const int64_t s = (std::max<int64_t>)(0, (endedMs - startedMs) / 1000);
        return std::to_string(s / 60) + UiText::REC_MINUTES + std::to_string(s % 60) + UiText::REC_SECONDS;
    }
}