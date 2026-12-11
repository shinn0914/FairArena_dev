#pragma once
#include "Link/AdminMessages.h"
#include <algorithm>
#include <cstdint>

/**
 * @file MatchStats.h
 * @brief 1試合の、1人ずつの成績（B2d-1）。ランクの計算と戦績に使う数を、試合の中の出来事から数える。
 *        ヘッダーだけ。ENet もシムも知らないので、試験で出来事を並べて確かめられる。
 *
 *        決まり（ランク設計 v8）：
 *          - ダメージは実際に減らした HP（倒した後の余りは入れない）
 *          - アシストは、自分が削った敵を、同じラウンドに味方が倒したとき（4人戦は味方がいないので付かない）
 *          - ファーストキルは、ラウンドの最初のキル
 *          - ラウンドの終わりに試合にいた数（roundsIn）で割って比べる。生き残ったラウンドも数える
 *          - 抜けた・切れた・外れたときの、いちばん多いチームの得点と消化したラウンドを残す（前半か後半かを決める）。
 *            戻ってきても消さない（ランクサーバーは、終わり方が「最後までいた」なら見ない）
 */
class MatchStats
{
public:
    /// @brief 試合の始まり。席の数と、席ごとのチーム
    void Start(int seatCount, const uint8_t* teams)
    {
        *this = MatchStats{};
        seats = std::clamp(seatCount, 0, ADMIN_SEATS);
        for (int i = 0; i < seats; ++i) team[i] = teams[i];
    }

    /// @brief ラウンドの始まり（全員を出現地点へ戻したとき）
    void RoundStart()
    {
        firstKillDone = false;
        for (auto& row : damaged) for (bool& d : row) d = false;
    }

    /// @brief 弾を1発撃った
    void Fired(int shooter)
    {
        if (Ok(shooter)) ++fired[shooter];
    }

    /// @brief 弾が当たった。dealt は実際に減らした HP、killed はこの1発で倒した
    void Hit(int shooter, int target, bool head, int dealt, bool killed)
    {
        if (!Ok(shooter) || !Ok(target)) return;
        ++hits[shooter];
        if (head) ++headHits[shooter];
        damage[shooter] += dealt;
        if (dealt > 0) damaged[shooter][target] = true;
        if (!killed) return;
        if (!firstKillDone)
        {
            firstKillDone = true;
            ++firstKills[shooter];
        }
        // 倒した人の味方で、このラウンドにこの敵を削っていた人にアシスト
        for (int i = 0; i < seats; ++i)
            if (i != shooter && team[i] == team[shooter] && damaged[i][target]) ++assists[i];
    }

    /// @brief ラウンドが終わった。present はその時に試合にいる（切れていない・抜けていない・外れていない）、alive は生きている
    void RoundEnd(const bool* present, const bool* alive)
    {
        for (int i = 0; i < seats; ++i)
        {
            if (!present[i]) continue;
            ++roundsIn[i];
            if (alive[i]) ++roundsSurvived[i];
        }
    }

    /// @brief 抜けた・切れた・外れた。その時のいちばん多いチームの得点と、消化したラウンド（何度も抜けたら最後の分）
    void Gone(int seat, int lead, int roundsPlayed)
    {
        if (!Ok(seat)) return;
        goneLead[seat] = Sat8(lead, 255);
        goneRound[seat] = Sat8(roundsPlayed, GONE_NEVER - 1);
    }

    /// @brief 要約に載せる形にする
    void Fill(int seat, AdminSeatResult& r) const
    {
        r = AdminSeatResult{};
        r.goneRound = GONE_NEVER;
        if (!Ok(seat)) return;
        r.damage = Sat16(damage[seat]);
        r.hits = Sat16(hits[seat]);
        r.headHits = Sat16(headHits[seat]);
        r.fired = Sat16(fired[seat]);
        r.assists = Sat16(assists[seat]);
        r.firstKills = Sat8(firstKills[seat], 255);
        r.roundsIn = Sat8(roundsIn[seat], 255);
        r.roundsSurvived = Sat8(roundsSurvived[seat], 255);
        r.goneLead = goneLead[seat];
        r.goneRound = goneRound[seat];
    }

private:
    bool Ok(int seat) const { return seat >= 0 && seat < seats; }
    static uint16_t Sat16(int v) { return (uint16_t)std::clamp(v, 0, 65535); }
    static uint8_t Sat8(int v, int hi) { return (uint8_t)std::clamp(v, 0, hi); }

    int seats = 0;
    uint8_t team[ADMIN_SEATS] = {};
    int damage[ADMIN_SEATS] = {}, hits[ADMIN_SEATS] = {}, headHits[ADMIN_SEATS] = {}, fired[ADMIN_SEATS] = {};
    int assists[ADMIN_SEATS] = {}, firstKills[ADMIN_SEATS] = {}, roundsIn[ADMIN_SEATS] = {}, roundsSurvived[ADMIN_SEATS] = {};
    uint8_t goneLead[ADMIN_SEATS] = {};
    uint8_t goneRound[ADMIN_SEATS] = { GONE_NEVER, GONE_NEVER, GONE_NEVER, GONE_NEVER };
    bool damaged[ADMIN_SEATS][ADMIN_SEATS] = {};   ///< このラウンドに [撃った人][敵] を削った
    bool firstKillDone = false;                    ///< このラウンドのキルがもう出た
};
