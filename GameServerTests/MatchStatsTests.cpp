#include "Fps/MatchStats.h"
#include "TestCheck.h"

/**
 * @file MatchStatsTests.cpp
 * @brief 1人ずつの成績の自己試験（B2d-1）。試合の中の出来事を並べて、ランク設計 v8 の決まりどおりに数えるかを確かめる。
 */
namespace MatchStatsTest
{
    using Test::Result;
    using Test::Check;

    /// @brief 2対2（席0・1がチーム0、席2・3がチーム1）
    MatchStats Team()
    {
        const uint8_t teams[4] = { 0, 0, 1, 1 };
        MatchStats s;
        s.Start(4, teams);
        s.RoundStart();
        return s;
    }

    /// @brief 撃った・当てた・ダメージ・頭
    void TestShots(Result& r)
    {
        MatchStats s = Team();
        s.Fired(0);
        s.Fired(0);
        s.Fired(0);
        s.Hit(0, 2, true, 40, false);
        s.Hit(0, 2, false, 25, false);
        AdminSeatResult a;
        s.Fill(0, a);
        Check(r, a.fired == 3 && a.hits == 2 && a.headHits == 1 && a.damage == 65,
            "stats: 撃った弾・当てた弾・頭・ダメージを数える");
        Check(r, a.goneRound == GONE_NEVER && a.roundsIn == 0, "stats: 抜けていなければ GONE_NEVER");
        s.Fill(9, a);
        Check(r, a.fired == 0 && a.goneRound == GONE_NEVER, "stats: ありえない席は 0 のまま");
    }

    /// @brief アシストとファーストキル
    void TestAssistFirstKill(Result& r)
    {
        MatchStats s = Team();
        s.Hit(1, 2, false, 30, false);   // 席1が席2を削る
        s.Hit(3, 2, false, 10, false);   // 倒される人の味方（席3）の分は数えない（試合では起きないが、数え方を見る）
        s.Hit(0, 2, false, 70, true);    // 席0が倒す
        s.Hit(2, 0, false, 100, true);   // 2人目のキルはファーストキルではない
        AdminSeatResult a0, a1, a2, a3;
        s.Fill(0, a0);
        s.Fill(1, a1);
        s.Fill(2, a2);
        s.Fill(3, a3);
        Check(r, a1.assists == 1 && a0.assists == 0 && a3.assists == 0,
            "stats: 削った敵を同じラウンドに味方が倒したらアシスト（倒した本人と敵には付かない）");
        Check(r, a0.firstKills == 1 && a2.firstKills == 0, "stats: ファーストキルはラウンドの最初のキルだけ");

        // 次のラウンドでは、前のラウンドに削った分はアシストにならない。ファーストキルは数え直す
        s.RoundStart();
        s.Hit(0, 3, false, 100, true);
        s.Fill(0, a0);
        s.Fill(1, a1);
        Check(r, a0.firstKills == 2 && a1.assists == 1, "stats: ラウンドが変わると、アシストとファーストキルを数え直す");

        // 倒した後の余り（dealt 0）では、アシストにならない
        s.RoundStart();
        s.Hit(1, 2, false, 0, false);
        s.Hit(0, 2, false, 100, true);
        s.Fill(1, a1);
        Check(r, a1.assists == 1, "stats: HP を減らしていない当たりは、アシストにならない");
    }

    /// @brief 4人戦は味方がいないので、アシストが付かない
    void TestFfa(Result& r)
    {
        const uint8_t teams[4] = { 0, 1, 2, 3 };
        MatchStats s;
        s.Start(4, teams);
        s.RoundStart();
        s.Hit(1, 2, false, 50, false);
        s.Hit(0, 2, false, 50, true);
        AdminSeatResult a1;
        s.Fill(1, a1);
        Check(r, a1.assists == 0, "stats: 4人戦ではアシストが付かない");
    }

    /// @brief 試合にいたラウンド・生き残ったラウンド・抜けたとき
    void TestRoundsAndGone(Result& r)
    {
        MatchStats s = Team();
        const bool present[4] = { true, true, false, true };
        const bool alive[4] = { true, false, false, true };
        s.RoundEnd(present, alive);
        s.RoundEnd(present, alive);
        AdminSeatResult a0, a1, a2;
        s.Fill(0, a0);
        s.Fill(1, a1);
        s.Fill(2, a2);
        Check(r, a0.roundsIn == 2 && a0.roundsSurvived == 2 && a1.roundsIn == 2 && a1.roundsSurvived == 0,
            "stats: ラウンドの終わりに試合にいた数と、生き残った数");
        Check(r, a2.roundsIn == 0, "stats: いなかったラウンドは数えない");

        s.Gone(2, 3, 4);
        s.Gone(2, 5, 7);   // 戻ってまた抜けたら、最後の分
        s.Fill(2, a2);
        Check(r, a2.goneLead == 5 && a2.goneRound == 7, "stats: 抜けたときの得点と消化したラウンド（最後の分）");

        // 新しい試合を始めたら、前の試合の分は残らない
        const uint8_t teams[2] = { 0, 1 };
        s.Start(2, teams);
        s.Fill(0, a0);
        Check(r, a0.roundsIn == 0 && a0.goneRound == GONE_NEVER, "stats: Start で数え直す");
    }
}

/// @brief 1人ずつの成績の自己試験を全部走らせる
void RunMatchStatsTests(Test::Result& r)
{
    MatchStatsTest::TestShots(r);
    MatchStatsTest::TestAssistFirstKill(r);
    MatchStatsTest::TestFfa(r);
    MatchStatsTest::TestRoundsAndGone(r);
}