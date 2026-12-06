#include "Fps/Detector.h"
#include "Fps/ShotJudge.h"
#include "TestCheck.h"

/**
 * @file DetectorTests.cpp
 * @brief チートの検知（M4）の部品の自己試験：ありえない入力の見分け方、時間の改造の窓、
 *        窓の中の回数、外す線、ラグ補償の引き戻しの向き、モードの読み方、管理ページへ送る形（M4b）。
 *        どの種類も「正直なクライアントが出す値は通し、出せない値だけを数える」ことを確かめる。
 */
namespace DetectorTest
{
    using Test::Result;
    using Test::Check;
    using namespace Detect;

    constexpr double TICK_MS = 1000.0 / 60.0;

    /// @brief 符号つきの角度（Angle16 の単位）を、送るときと同じく uint16 に入れる
    uint16_t Pitch16(int v) { return (uint16_t)(int16_t)v; }

    PlayerInputPacket HonestInput()
    {
        PlayerInputPacket p{};
        p.tick = 100;
        p.bufferTicks = 4;
        for (int k = 0; k < 3; ++k)
        {
            p.buttons[k] = BTN_FWD | BTN_SHOOT;
            p.yaw[k] = 12345;
            p.pitch[k] = Pitch16(-16275);   // クライアントが止める下の端（-89.4°）
        }
        return p;
    }

    void Stage1(Result& r)
    {
        Check(r, !PitchOutOfRange(Pitch16(16275)) && !PitchOutOfRange(Pitch16(-16275)), "検知: クライアントが止める ±89.4° は通す");
        Check(r, !PitchOutOfRange(Pitch16(16384)) && !PitchOutOfRange(Pitch16(-16384)), "検知: ちょうど ±90° も通す");
        Check(r, PitchOutOfRange(Pitch16(16385)) && PitchOutOfRange(Pitch16(-16385)), "検知: ±90° を超えたら数える");
        Check(r, PitchOutOfRange(Pitch16(32767)) && PitchOutOfRange(Pitch16(-32768)), "検知: 真後ろ向きも数える");

        Check(r, !UnusedButtons(BUTTONS_USED) && !UnusedButtons(0), "検知: 使っているボタンは全部押しても通す");
        Check(r, UnusedButtons(128) && UnusedButtons(BTN_FWD | 128), "検知: 使っていないビット（128）は数える");
        Check(r, BUTTONS_USED == 127, "検知: 使っているボタンは下の7ビット");

        Check(r, CheckInput(HonestInput(), 7) == 0, "検知: 正直な入力は何も数えない");

        PlayerInputPacket p = HonestInput();
        p.pitch[2] = Pitch16(20000);   // 重ねて送る古い分だけ書き換えても
        Check(r, CheckInput(p, 7) == (1u << (uint32_t)Kind::Pitch), "検知: 重ねて送る古い分の向きも見る");

        p = HonestInput();
        p.buttons[1] = 0xFF;
        Check(r, Has(CheckInput(p, 7), Kind::Buttons) && !Has(CheckInput(p, 7), Kind::Pitch), "検知: ボタンだけなら、ボタンだけ数える");

        p = HonestInput();
        p.bufferTicks = 7;
        Check(r, CheckInput(p, 7) == 0, "検知: バッファの申告は上限ちょうど（7）なら通す");
        p.bufferTicks = 8;
        Check(r, CheckInput(p, 7) == (1u << (uint32_t)Kind::Buffer), "検知: 上限を超えたら数える");
    }

    /// @brief 一定の速さで入力を届けて、何倍に見えるか。jitterTicks だけ遅れる入力を混ぜる
    double FeedSteady(double speed, double seconds, int jitterTicks, bool* judgedOut = nullptr)
    {
        SpeedWindow w;
        double last = 0.0;
        bool judged = false;
        const double base = 5000.0;   // クライアントの番号は、サーバーの時計とは関係ない所から始まる
        for (double t = 0.0; t <= seconds * 1000.0; t += TICK_MS)
        {
            const uint32_t tick = (uint32_t)(base + t / TICK_MS * speed);
            // 3つに1つは回線で遅れて届く（番号は古い）
            const int late = ((int)(t / TICK_MS) % 3 == 0) ? jitterTicks : 0;
            double ratio = 0.0;
            if (w.Feed(tick - late, 100000.0 + t, ratio)) { last = ratio; judged = true; }
        }
        if (judgedOut) *judgedOut = judged;
        return last;
    }

    void Speed(Result& r)
    {
        bool judged = false;
        const double honest = FeedSteady(1.0, 35.0, 4, &judged);
        Check(r, judged && honest > 0.99 && honest < 1.01, "検知: 正直な速さ（遅れが混ざっても）は 1倍に見える");
        Check(r, FeedSteady(1.1, 35.0, 4) > 1.09, "検知: 1.1倍速く回すと 1.1倍に見える");
        Check(r, FeedSteady(1.03, 35.0, 0) < SPEED_RATIO_LIMIT, "検知: 3% 速いだけなら線の下");

        // 最初の窓は比べる相手が無いので、10秒では何も言わない
        FeedSteady(1.5, 9.0, 0, &judged);
        Check(r, !judged, "検知: 窓が2つ閉じるまでは比べない");

        // 回線が2秒止まって、止まっていた分がまとめて届いても、速いとは見ない
        SpeedWindow w;
        double worst = 0.0;
        const double startMs = 50000.0;
        uint32_t sent = 0;
        for (double t = 0.0; t <= 40000.0; t += TICK_MS)
        {
            sent = (uint32_t)(t / TICK_MS);
            const bool stalled = (t >= 12000.0 && t < 14000.0);   // この間はサーバーに何も届かない
            if (stalled) continue;
            double ratio = 0.0;
            if (w.Feed(sent, startMs + t, ratio) && ratio > worst) worst = ratio;
        }
        Check(r, worst > 0.0 && worst < 1.01, "検知: 回線が止まった後にまとめて届いても、速いとは見ない");

        // 起動し直して番号が小さくなっても（A2 の復帰）、速いとは見ない
        SpeedWindow w2;
        worst = 0.0;
        for (double t = 0.0; t <= 40000.0; t += TICK_MS)
        {
            uint32_t tick = (uint32_t)(t / TICK_MS) + 90000;
            if (t >= 15000.0) tick = (uint32_t)((t - 15000.0) / TICK_MS);   // 0 から振り直し
            double ratio = 0.0;
            if (w2.Feed(tick, startMs + t, ratio) && ratio > worst) worst = ratio;
        }
        Check(r, worst < 1.01, "検知: 番号を振り直しても、速いとは見ない");

        // ラウンドの合間（8秒動いて3秒止まる）。人のクライアントは合間に tick を進めず、ボットは進める。
        // サーバーは合間の入力を受け取らず、時計を止める（Hold）
        auto rounds = [](double speed, bool tickInInterval, uint32_t& strikesMax) {
            SpeedWindow w;
            double best = 0.0, clientTick = 1000.0;
            uint32_t strikes = 0;
            bool held = false;
            strikesMax = 0;
            for (int k = 0; k < 3600; ++k)   // 60秒
            {
                const double t = 200000.0 + k * TICK_MS;
                const bool interval = (k % 660) >= 480;
                if (interval != held) { held = interval; w.Hold(interval, t); }
                if (!interval || tickInInterval) clientTick += speed;
                if (interval) continue;
                double ratio = 0.0;
                if (w.Feed((uint32_t)clientTick, t, ratio))
                {
                    if (ratio > best) best = ratio;
                    strikes = ratio > SPEED_RATIO_LIMIT ? strikes + 1 : 0;
                    if (strikes > strikesMax) strikesMax = strikes;
                }
            }
            return best;
            };
        uint32_t sm = 0;
        const double human = rounds(1.0, false, sm);
        Check(r, human > 0.99 && human < 1.01 && sm == 0, "検知: ラウンドの合間に tick を止める人のクライアントも 1倍に見える");
        const double bot = rounds(1.0, true, sm);
        Check(r, bot > 0.99 && bot < 1.01 && sm == 0, "検知: 合間にも tick を進めるボットも 1倍に見える");
        const double cheat = rounds(1.1, false, sm);
        Check(r, cheat > 1.09 && sm >= SPEED_STRIKE_LIMIT, "検知: 短いラウンドでも、1.1倍の改造は続けて速いと見える");
    }

    void Window(Result& r)
    {
        WindowCount c(100);
        Check(r, c.Hit(10) == 1 && c.Hit(50) == 2 && c.Hit(109) == 3, "検知: 窓の中の回数を数える");
        Check(r, c.InWindow(110) == 2, "検知: 窓から出た分は数えない");
        Check(r, c.Hit(300) == 1, "検知: 長く空けば1から");
        c.Reset();
        Check(r, c.InWindow(300) == 0, "検知: 消せる");

        // 古い申告：フレームが詰まって続いた3回（6 tick おき）は1回。ずっと続けば1秒ごとに1回
        WindowCount o(OLDVIEW_WINDOW_TICKS, OLDVIEW_MERGE_TICKS);
        Check(r, o.Hit(1000) == 1 && o.Hit(1006) == 1 && o.Hit(1012) == 1, "検知: 1秒の中の古い申告はまとめて1回");
        Check(r, o.Hit(1100) == 2, "検知: 1秒空けば次の1回");
        WindowCount keep(OLDVIEW_WINDOW_TICKS, OLDVIEW_MERGE_TICKS);
        uint32_t n = 0;
        for (uint32_t t = 0; t < 180; t += 6) n = keep.Hit(5000 + t);
        Check(r, n == OLDVIEW_LIMIT, "検知: 古い申告をずっと続けると、3秒で外す線に届く");
    }

    void Line(Result& r)
    {
        Seat s;
        Check(r, !CrossesLine(Kind::Pitch, s), "外す線: 0回なら越えない");
        s.counts[(int)Kind::Pitch] = 1;
        Check(r, CrossesLine(Kind::Pitch, s), "外す線: ありえない向きは1回で越える");
        s.counts[(int)Kind::Buttons] = 1;
        s.counts[(int)Kind::Buffer] = 1;
        Check(r, CrossesLine(Kind::Buttons, s) && CrossesLine(Kind::Buffer, s), "外す線: ボタンとバッファも1回で");

        s.counts[(int)Kind::ViewAhead] = 100;
        s.counts[(int)Kind::Stuffing] = 100;
        Check(r, CrossesLine(Kind::ViewAhead, s), "外す線: 届く前の tick も1回で越える（M4d で段1に上げた）");
        Check(r, !CrossesLine(Kind::Stuffing, s), "外す線: 詰め込みは数えるだけ");

        s.speedStrikes = SPEED_STRIKE_LIMIT - 1;
        Check(r, !CrossesLine(Kind::Speed, s), "外す線: 速い窓が1つだけなら越えない");
        s.speedStrikes = SPEED_STRIKE_LIMIT;
        Check(r, CrossesLine(Kind::Speed, s), "外す線: 続けて速かったら越える");

        s.oldViewInWindow = OLDVIEW_LIMIT - 1;
        Check(r, !CrossesLine(Kind::OldView, s), "外す線: 古い申告が窓の中で少しなら越えない");
        s.oldViewInWindow = OLDVIEW_LIMIT;
        Check(r, CrossesLine(Kind::OldView, s), "外す線: 窓の中で続いたら越える");
    }

    void RewindSide(Result& r)
    {
        bool clamped = false;
        RewindClamp side = RewindClamp::TooOld;
        LimitDeclaredRewind(10.0, 6.0, 2, clamped, &side);
        Check(r, !clamped && side == RewindClamp::None, "引き戻し: 範囲の中なら None");
        LimitDeclaredRewind(1.0, 6.0, 2, clamped, &side);
        Check(r, clamped && side == RewindClamp::TooNew, "引き戻し: 届くより新しい申告は TooNew");
        LimitDeclaredRewind(100.0, 6.0, 2, clamped, &side);
        Check(r, clamped && side == RewindClamp::TooOld, "引き戻し: 古すぎる申告は TooOld");
        Check(r, LimitDeclaredRewind(100.0, 6.0, 2, clamped) == LimitDeclaredRewind(100.0, 6.0, 2, clamped, &side),
            "引き戻し: 向きを聞いても、聞かなくても同じ値");

        // 数えるのは大きく超えたときだけ（M4d の計測の値。フレームの詰まり 32/16.6・clumsy 36/29.6・改造のまね 45/16.6）
        Check(r, !CountsAsOldView(32.0, 16.6) && !CountsAsOldView(36.0, 29.6), "検知: フレームの詰まりと回線の揺れで少し古いだけなら数えない");
        Check(r, CountsAsOldView(45.0, 16.6), "検知: 信用する範囲を大きく超えた古い申告は数える");
        Check(r, !CountsAsViewAhead(1.0, 2.0) && CountsAsViewAhead(-17.0, 2.0), "検知: 届く前の申告は、端数を超えて新しいときだけ数える");
    }

    /// @brief 申告（1/256 tick 単位）
    uint32_t View(double tick) { return (uint32_t)(tick * VIEW_TICK_ONE); }

    void Lag(Result& r)
    {
        ViewLag v;
        for (uint32_t t = 100; t < 160; ++t) v.Feed(t, View(t - 10));
        Check(r, v.Lag() == 0.0, "画面の止まり: 申告が入力と同じ速さで進む間は 0");

        // 下りが止まった：申告は最後に届いた tick（149）のまま、入力だけ進む
        for (uint32_t t = 160; t < 220; ++t) v.Feed(t, View(149));
        Check(r, v.Lag() == 60.0, "画面の止まり: 止まっていた tick の数だけ積もる");
        v.Feed(220, View(210));
        Check(r, v.Lag() == 0.0, "画面の止まり: まとめて届いて今に追いつけば 0 に戻る");

        // 止まっている途中に、遅れた1つだけ届いた（申告が少しだけ進んだ）
        for (uint32_t t = 221; t < 261; ++t) v.Feed(t, View(210));
        v.Feed(261, View(215));
        for (uint32_t t = 262; t < 281; ++t) v.Feed(t, View(215));
        Check(r, v.Lag() == 60.0 - 5.0, "画面の止まり: 途中で1つだけ届いても、止まっていた長さは消えない");

        // 申告の表示の速さが ±5% 揺れる（Net/TickClock）。追いついている間は 0 のまま
        ViewLag w;
        for (uint32_t t = 0; t < 60; ++t) w.Feed(1000 + t, View(990.0 + t * 1.05));
        Check(r, w.Lag() == 0.0, "画面の止まり: 表示が少し速く進む間は 0 のまま");
        for (uint32_t t = 60; t < 120; ++t) w.Feed(1000 + t, View(990.0 + 63.0 + (t - 60) * 0.95));
        Check(r, w.Lag() > 2.9 && w.Lag() < 3.1, "画面の止まり: 少し遅く進んだ分だけ積もる");

        // 撃つ入力だけ 40 tick 古い tick を申告する改造：申告が戻った分は止まりにしない
        ViewLag c;
        for (uint32_t t = 500; t < 560; ++t) c.Feed(t, View(t - 10));
        c.Feed(560, View(560 - 50));
        Check(r, c.Lag() == 1.0 && CountsAsOldView(50.0, 17.0, c.Lag()), "画面の止まり: 申告が戻った分は差し引かない（撃つときだけ古くする改造は数える）");

        w.Feed(1200, 0);
        Check(r, w.Lag() == 0.0, "画面の止まり: 申告が無ければ測り直す");
        w.Feed(1201, View(1190));
        w.Feed(1260, View(1190));
        w.Feed(30, View(20));
        Check(r, w.Lag() == 0.0, "画面の止まり: 入力の番号が戻ったら測り直す");

        // ラウンドの合間（3秒＝180 tick）：シムが止まって申告も止まるが、入力の tick は進む。
        // 1ラウンド目は入力より 10 古いシムの tick を申告し、シムは 2049 で止まる。2ラウンド目は入力 2240・シム 2050 から
        ViewLag g;
        for (uint32_t t = 2000; t < 2060; ++t) g.Feed(t, View(t - 10.0));
        ViewLag noReset = g;
        noReset.Feed(2240, View(2050));
        Check(r, noReset.Lag() == 180.0 && !CountsAsOldView(51.0, 17.0, noReset.Lag()),
            "画面の止まり: 合間の後に測り直さないと、合間の分が積もって古い申告を数えない（12/06 に EC2 で見つけた）");
        g.Reset();   // GameSession は入力の番号を組み直すときに呼ぶ
        g.Feed(2240, View(2050));
        for (uint32_t t = 2241; t < 2300; ++t) g.Feed(t, View(t - 190.0 - 40.0));   // 2ラウンド目から 40 tick 古い申告の改造
        Check(r, g.Lag() == 1.0 && CountsAsOldView(51.0, 17.0, g.Lag()),
            "画面の止まり: 合間の後に測り直せば、2ラウンド目からの改造も数える");

        // 11/16 22:50 の記録の値（止まっていた長さは、ふだんの巻き戻しを除いた分）
        Check(r, CountsAsOldView(42.0, 17.0) && !CountsAsOldView(42.0, 17.0, 31.0),
            "検知: 止まっていた分を差し引けば、11/16 の1回目（back=42 limit=17）は数えない");
        Check(r, CountsAsOldView(117.0, 41.0) && !CountsAsOldView(117.0, 41.0, 82.0),
            "検知: 止まっていた分を差し引けば、11/16 の3回目（back=117 limit=41）も数えない");
        Check(r, CountsAsOldView(45.0, 16.6, 0.0), "検知: 止まっていなければ、今までどおり数える");
    }

    /**
     * @brief 6 tick おきに撃ちながら、下りが止まる（11/16 22:50 の形：約1秒と約1.6秒、4秒あけて）。
     *        ふだんの巻き戻しは 11 tick、信用する範囲の古い端は 17 tick（11/16 の1回目の値）
     * @param useLag 止まっていた分を差し引くか（false は直す前）
     * @param cheat  改造のまね：止まらず、いつも 40 tick 古い tick を申告する（LoadTestClient の --cheat=old-view）
     * @param firstLineTick 外す線に届いた tick を書く（届かなければ 0）
     * @return 窓の中の回数の最大
     */
    uint32_t StallRun(bool useLag, bool cheat, uint32_t& firstLineTick)
    {
        const double limit = 17.0;
        WindowCount count(OLDVIEW_WINDOW_TICKS, OLDVIEW_MERGE_TICKS);
        ViewLag lag;
        uint32_t maxCount = 0;
        firstLineTick = 0;
        double view = 0.0;
        for (uint32_t t = 600; t < 2400; ++t)
        {
            const bool stalled = !cheat && ((t >= 1200 && t < 1260) || (t >= 1500 && t < 1596));
            if (!stalled) view = (double)t - 11.0 - (cheat ? 40.0 : 0.0);
            lag.Feed(t, View(view));
            if (t % 6 != 0) continue;
            const double back = (double)t - view;
            if (back <= limit || !CountsAsOldView(back, limit, useLag ? lag.Lag() : 0.0)) continue;
            const uint32_t n = count.Hit(t);
            if (n > maxCount) maxCount = n;
            if (n >= OLDVIEW_LIMIT && firstLineTick == 0) firstLineTick = t;
        }
        return maxCount;
    }

    void Stall(Result& r)
    {
        uint32_t line = 0;
        Check(r, StallRun(false, false, line) >= OLDVIEW_LIMIT, "下りの止まり: 直す前は、止まりが2回で外す線に届いていた（11/16 の再現）");
        Check(r, StallRun(true, false, line) == 0 && line == 0, "下りの止まり: 止まっていた分を差し引けば1回も数えない");
        const uint32_t cheatCount = StallRun(true, true, line);
        Check(r, cheatCount >= OLDVIEW_LIMIT && line > 0 && line - 600 <= 2 * OLDVIEW_MERGE_TICKS + 6,
            "下りの止まり: 改造のまね（いつも 40 tick 古い）は、今までどおり約2秒で外す線に届く");
    }

    void Modes(Result& r)
    {
        Mode m = Mode::Off;
        Check(r, ParseMode("record", m) && m == Mode::Record, "モード: record");
        Check(r, ParseMode("enforce", m) && m == Mode::Enforce, "モード: enforce");
        Check(r, ParseMode("off", m) && m == Mode::Off, "モード: off");
        Check(r, !ParseMode("kick", m) && m == Mode::Off, "モード: 知らない値は読まず、元のまま");
        Check(r, std::string(Info(Kind::Speed).name) == "speed" && Info(Kind::Speed).stage == Stage::Suspicious, "種類: 名前と段");
        Check(r, std::string(Info(Kind::Count).name) == "unknown", "種類: 範囲の外は unknown");
    }

    void Admin(Result& r)
    {
        bool same = true;
        for (int k = 0; k < KIND_COUNT; ++k)
            same = same && std::string(Info((Kind)k).name) == AdminDetectKind(k).name && (int)Info((Kind)k).stage == AdminDetectKind(k).stage;
        Check(r, same && std::string(AdminDetectKind(KIND_COUNT).name) == "unknown",
            "管理ページ: 種類の名前と段は、ランクサーバーが読む表（AdminDetectKind）と同じ");

        Seat s;
        s.counts[(int)Kind::Pitch] = 70000;   // 16bit を超えても頭打ち
        s.speedLastRatio = 1.0234;
        s.speedMaxRatio = 1.102;
        s.speedStrikes = 2;
        s.oldViewMax = 4;
        s.overLine = true;
        s.overLineKind = Kind::Speed;
        AdminSeatDetect a{};
        FillAdmin(s, 2, a);
        Check(r, a.counts[(int)Kind::Pitch] == 65535 && a.speedLast1000 == 1023 && a.speedMax1000 == 1102 && a.speedStrikes == 2 &&
            a.oldViewInWindow == 2 && a.oldViewMax == 4 && a.line == (int)Kind::Speed + 1,
            "管理ページ: 1席分の記録を送る形にする（線は種類 + 1）");
        FillAdmin(Seat{}, 0, a);
        Check(r, a.line == 0 && a.speedMax1000 == 0 && a.counts[(int)Kind::Pitch] == 0, "管理ページ: 何も無ければ 0（線の 0 は越えていない）");

        AdminDetectRules rules{};
        FillRules(Mode::Record, rules);
        Check(r, rules.mode == DETECT_RECORD && rules.speedLimit1000 == 1050 && rules.speedStrikeLimit == SPEED_STRIKE_LIMIT &&
            rules.oldViewLimit == OLDVIEW_LIMIT && rules.oldViewWindowS == 30, "管理ページ: モードと外す線を送る形にする");
    }
}

void RunDetectorTests(Test::Result& r)
{
    DetectorTest::Stage1(r);
    DetectorTest::Speed(r);
    DetectorTest::Window(r);
    DetectorTest::Line(r);
    DetectorTest::RewindSide(r);
    DetectorTest::Lag(r);
    DetectorTest::Stall(r);
    DetectorTest::Modes(r);
    DetectorTest::Admin(r);
}