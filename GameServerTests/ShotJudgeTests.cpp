#include "Fps/ShotJudge.h"
#include "TestCheck.h"
#include <cmath>

/**
 * @file ShotJudgeTests.cpp
 * @brief 弾の当たり判定の自己試験（step2b）。
 *
 *        決まった配置を JudgeShot と ApplyHits に渡して、「いちばん手前の敵に当たる・
 *        味方と倒れた人はすり抜ける・壁で止まる・同じ tick の撃ち合いは相討ち」を確かめる。
 *        床は y = -1。足元から目までは 1.5 なので、床に立つ人の目は y = 0.5。
 *        胴は足元から 1.55 まで、頭は 1.55〜1.85。
 */
namespace ShotJudgeTest
{
    using Test::Result;
    using Test::Check;

    constexpr float FLOOR_Y = -1.0f;
    constexpr float EYE_Y = 0.5f;

    /// @brief 床に立っていて、弾が当たりうる人
    ShotTarget Enemy(float x, float z)
    {
        ShotTarget t;
        t.canBeHit = true;
        t.x = x; t.y = FLOOR_Y; t.z = z;
        return t;
    }

    /// @brief 床に立つ人の目から、(tx, ty, tz) へ向かう弾
    ShotRay RayFromTo(float ox, float oz, float tx, float ty, float tz)
    {
        float dx = tx - ox, dy = ty - EYE_Y, dz = tz - oz;
        float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        return ShotRay{ ox, EYE_Y, oz, dx / len, dy / len, dz / len };
    }

    /// @brief 弾は、通り道でいちばん手前の敵1人だけに当たる。席の順番には左右されない
    void TestNearest(Result& r)
    {
        const std::vector<AABB> noWalls;
        const ShotRay ray = RayFromTo(0, 0, 0, EYE_Y, 1);   // 原点から +Z へ水平に

        ShotTarget t1[3] = { ShotTarget{}, Enemy(0, 10), Enemy(0, 5) };
        ShotHit h = JudgeShot(ray, t1, 3, noWalls);
        Check(r, h.target == 2, "shot: 遠い席1より手前の席2に当たる");
        Check(r, std::fabs(h.dist - 4.6f) < 0.01f, "shot: 当たった所までの距離は 5 - 胴の半分 0.4");

        ShotTarget t2[3] = { ShotTarget{}, Enemy(0, 5), Enemy(0, 10) };
        Check(r, JudgeShot(ray, t2, 3, noWalls).target == 1, "shot: 席を入れ替えても手前の人に当たる");
    }

    /// @brief 味方と倒れた人（canBeHit が false）は、弾がすり抜ける
    void TestPassThrough(Result& r)
    {
        const std::vector<AABB> noWalls;
        const ShotRay ray = RayFromTo(0, 0, 0, EYE_Y, 1);

        ShotTarget t[3] = { ShotTarget{}, Enemy(0, 10), Enemy(0, 5) };
        t[2].canBeHit = false;   // 手前にいるのは味方か、倒れた人
        Check(r, JudgeShot(ray, t, 3, noWalls).target == 1, "shot: 手前の味方・倒れた人をすり抜けて、後ろの敵に当たる");

        t[1].canBeHit = false;
        Check(r, JudgeShot(ray, t, 3, noWalls).target == -1, "shot: 当たりうる人がいなければ、誰にも当たらない");
    }

    /// @brief 頭を狙えば頭、胴を狙えば胴。外れたら誰にも当たらない
    void TestHeadBodyMiss(Result& r)
    {
        const std::vector<AABB> noWalls;
        ShotTarget t[2] = { ShotTarget{}, Enemy(0, 5) };

        ShotHit head = JudgeShot(RayFromTo(0, 0, 0, FLOOR_Y + 1.7f, 5), t, 2, noWalls);
        Check(r, head.target == 1 && head.head, "shot: 頭の高さを狙えば頭に当たる");

        ShotHit body = JudgeShot(RayFromTo(0, 0, 0, FLOOR_Y + 1.0f, 5), t, 2, noWalls);
        Check(r, body.target == 1 && !body.head, "shot: 胴の高さを狙えば胴に当たる");

        ShotHit miss = JudgeShot(RayFromTo(0, 0, 5, EYE_Y, 0), t, 2, noWalls);
        Check(r, miss.target == -1, "shot: 横へ撃てば当たらない");
    }

    /// @brief 間に壁があれば、弾はそこで止まる
    void TestWall(Result& r)
    {
        std::vector<AABB> walls;
        walls.push_back(AABB{ -1.0f, -1.0f, 2.8f, 1.0f, 1.0f, 3.2f });   // z = 3 の壁（上端 y = 1.0）
        ShotTarget t[3] = { ShotTarget{}, Enemy(0, 5), Enemy(3, 5) };

        Check(r, JudgeShot(RayFromTo(0, 0, 0, EYE_Y, 5), t, 3, walls).target == -1, "shot: 壁の向こうの敵には当たらない");
        Check(r, JudgeShot(RayFromTo(0, 0, 3, EYE_Y, 5), t, 3, walls).target == 2, "shot: 壁の横の敵には当たる");
    }

    /// @brief 同じ tick の撃ち合いは、両方の当たりを探してからまとめて HP を減らすので、相討ちになる
    void TestTrade(Result& r)
    {
        const std::vector<AABB> noWalls;
        ServerPlayer players[2];
        players[0].hp = 10; players[0].x = 0; players[0].y = FLOOR_Y; players[0].z = -5;
        players[1].hp = 10; players[1].x = 0; players[1].y = FLOOR_Y; players[1].z = 5;

        // 1) 両方の弾の当たる相手を、tick の始めの生死で探す（まだ誰も倒れていない）
        ShotTarget from0[2] = { ShotTarget{}, Enemy(0, 5) };
        ShotTarget from1[2] = { Enemy(0, -5), ShotTarget{} };
        ShotHit h0 = JudgeShot(RayFromTo(0, -5, 0, EYE_Y, 5), from0, 2, noWalls);
        ShotHit h1 = JudgeShot(RayFromTo(0, 5, 0, EYE_Y, -5), from1, 2, noWalls);
        Check(r, h0.target == 1 && h1.target == 0, "trade: 2人とも相手に当たる");

        // 2) まとめて HP を減らす。どちらも1発で倒れる
        LandedHit hits[2] = { { 1, 10, 0 }, { 0, 10, 0 } };
        int downed = ApplyHits(hits, 2, players, 2);
        Check(r, downed == 2 && !players[0].alive && !players[1].alive, "trade: 同じ tick に撃ち合えば、両方倒れる");
        Check(r, hits[0].remainingHp == 0 && hits[1].remainingHp == 0, "trade: HitResult の残り HP は両方 0");
    }

    /// @brief 倒れない当たりと、同じ人に2発当たったとき
    void TestApplyHits(Result& r)
    {
        ServerPlayer players[2];
        players[0].hp = 100;
        players[1].hp = 15;

        LandedHit one[1] = { { 0, 10, 0 } };
        Check(r, ApplyHits(one, 1, players, 2) == 0 && players[0].alive && one[0].remainingHp == 90,
            "apply: HP が残れば倒れない");

        LandedHit two[2] = { { 1, 10, 0 }, { 1, 10, 0 } };
        int downed = ApplyHits(two, 2, players, 2);
        Check(r, two[0].remainingHp == 5 && two[1].remainingHp == 0, "apply: 2発目で HP が 0 になる（0 より下にはならない）");
        Check(r, downed == 1 && !players[1].alive, "apply: 2発受けた人は1回だけ倒れる");
        Check(r, two[0].dealt == 10 && two[1].dealt == 5 && !two[0].killed && two[1].killed,
            "apply: ダメージは実際に減らした分（倒した後の余りは入れない）。キルは HP を 0 にした1発");

        // 同じ tick に、もう HP が 0 の人へ重ねて当たった（成績のキルを2回数えない、B2d-1）
        players[0].hp = 30;
        LandedHit over[2] = { { 0, 40, 0 }, { 0, 40, 0 } };
        ApplyHits(over, 2, players, 2);
        Check(r, over[0].killed && !over[1].killed && over[0].dealt == 30 && over[1].dealt == 0,
            "apply: 倒れる人に重ねて当たっても、キルとダメージは1発目の分だけ");
    }

    /// @brief 撃った人が申告した巻き戻しを、信用する範囲に収める（E part 2）
    void TestRewindLimit(Result& r)
    {
        // 回線の往復と ATD が 3 tick、キュー待ちが 2 tick の人
        const double measured = 3.0;
        const uint32_t qw = 2;
        bool clamped = false;

        // 補間のバッファが上限（100ms）の正直な申告。フレームが止まった直後の、まとめて届いた分も足す
        const double honest = measured + qw + TickClock::MAX_BUFFER_MS / TickClock::TICK_MS;
        Check(r, LimitDeclaredRewind(honest, measured, qw, clamped) == honest && !clamped,
            "rewind: バッファが上限（100ms）の正直な申告は、そのまま使う");
        Check(r, LimitDeclaredRewind(honest + 4.0, measured, qw, clamped) == honest + 4.0 && !clamped,
            "rewind: フレームが止まった直後（さらに 4 tick 古い）も、そのまま使う");

        // それより古い申告（隠れる前の相手を撃とうとする）は、上限まで引き戻す
        const double hi = measured + qw + MAX_VIEW_BUFFER_TICKS + VIEW_SLACK_TICKS;
        Check(r, LimitDeclaredRewind(hi + 10.0, measured, qw, clamped) == hi && clamped,
            "rewind: 上限より古い申告は、上限まで引き戻す");
        Check(r, (MAX_VIEW_BUFFER_TICKS + VIEW_SLACK_TICKS) * TickClock::TICK_MS <= 200.0,
            "rewind: 回線とキュー待ちより古くてよいのは 200ms まで（以前は 433ms）");

        // 入力がサーバーに届いた tick より新しい相手は、画面に出ていたはずがない
        Check(r, LimitDeclaredRewind(1.0, measured, qw, clamped) == (double)qw && clamped,
            "rewind: 届いた tick より新しい申告は、届いた tick まで戻す");
    }
}

/// @brief 弾の当たり判定の自己試験を全部走らせる
void RunShotJudgeTests(Test::Result& r)
{
    ShotJudgeTest::TestNearest(r);
    ShotJudgeTest::TestPassThrough(r);
    ShotJudgeTest::TestHeadBodyMiss(r);
    ShotJudgeTest::TestWall(r);
    ShotJudgeTest::TestTrade(r);
    ShotJudgeTest::TestApplyHits(r);
    ShotJudgeTest::TestRewindLimit(r);
}