#include "Scene/TitleScene.h"
#include "Scene/TitleStage.h"
#include "App/Input.h"
#include"UI/UiText.h"
#include "Network/PlayerAccount.h"
#include <algorithm>
#include <cmath>

namespace
{
    constexpr int MODE_COUNT = 3;

    /// @brief 人が選べるモード。2対2 と4人戦は step4c で開けた。
    ///        クライアントで開けるモードはここ1か所で決める（サーバー側は GameServer の SUPPORTED_MODES）
    constexpr bool MODE_OPEN[MODE_COUNT] = { true, true, true };

    // モードのカードの配置（HUD の 1280x720 座標）
    constexpr float CARD_W = 220.0f;
    constexpr float CARD_GAP = 30.0f;
    /// @brief カードの上端と高さ。真ん中は後ろの試合を見せるので、カードは下に置く。
    ///        ログインしている間は段位の行の分だけ高くし、その分だけ上へ出す（下端はそろえる。B2b）
    float CardY() { return PlayerAccount::Get().LoggedIn() ? 468.0f : 500.0f; }
    float CardH() { return PlayerAccount::Get().LoggedIn() ? 116.0f : 84.0f; }

    /// @brief i 番目のカードの左端。3枚を画面の左右の真ん中にそろえる
    float CardX(int i)
    {
        const float total = CARD_W * MODE_COUNT + CARD_GAP * (MODE_COUNT - 1);
        return (UiParts::SCREEN_W - total) * 0.5f + i * (CARD_W + CARD_GAP);
    }

    /// @brief カーソルが乗っているカードの番号。どれにも乗っていなければ -1
    int HoveredCard()
    {
        float mx = 0.0f, my = 0.0f;
        if (!UiParts::CursorToHud(mx, my)) return -1;
        if (my < CardY() || my > CardY() + CardH()) return -1;
        for (int i = 0; i < MODE_COUNT; ++i)
            if (mx >= CardX(i) && mx <= CardX(i) + CARD_W) return i;
        return -1;
    }

    // 接続診断のボタン（右下。開始の案内とは重ならない）
    constexpr float DIAG_X = 1060.0f;
    constexpr float DIAG_Y = 662.0f;
    constexpr float DIAG_W = 190.0f;
    constexpr float DIAG_H = 40.0f;

    /// @brief カーソルが接続診断のボタンに乗っているか
    bool HoveredDiag()
    {
        float mx = 0.0f, my = 0.0f;
        if (!UiParts::CursorToHud(mx, my)) return false;
        return mx >= DIAG_X && mx <= DIAG_X + DIAG_W && my >= DIAG_Y && my <= DIAG_Y + DIAG_H;
    }

    // アカウントのボタン（右上。B2b）
    constexpr float ACC_X = 990.0f;
    constexpr float ACC_Y = 18.0f;
    constexpr float ACC_W = 260.0f;
    constexpr float ACC_H = 44.0f;

    /// @brief カーソルがアカウントのボタンに乗っているか
    bool HoveredAccount()
    {
        float mx = 0.0f, my = 0.0f;
        if (!UiParts::CursorToHud(mx, my)) return false;
        return mx >= ACC_X && mx <= ACC_X + ACC_W && my >= ACC_Y && my <= ACC_Y + ACC_H;
    }

    // さわらないときにメニューを薄くする（後ろの試合を見せる）
    constexpr float IDLE_SEC = 15.0f;    // さわらずにこの秒数たったら薄くする
    constexpr float FADE_OUT = 1.5f;     // 薄くするのにかける秒数
    constexpr float FADE_IN = 0.25f;     // 戻すのにかける秒数（さわったらすぐ見えるように短く）

    /// @brief 色を k 倍の濃さにする。乗算済みアルファなので、rgb にも a にも掛ける
    DirectX::XMVECTORF32 Fade(DirectX::XMVECTORF32 c, float k)
    {
        return UiParts::Rgba(c.f[0] * k, c.f[1] * k, c.f[2] * k, c.f[3] * k);
    }

    /// @brief 選べるモードの数。2つ以上のときだけ「← → でモードを選ぶ」を出す
    int OpenModeCount()
    {
        int n = 0;
        for (bool open : MODE_OPEN) if (open) ++n;
        return n;
    }
}

TitleScene::TitleScene(Graphics& graphics, GameMode initialMode, AudioManager& audio, TitleStage& stage)
    : audio(audio), stage(stage)
{
    // 前に選んだモードが今は選べない（開け閉めを変えた）ときは、1対1 に戻す
    const int i = (int)initialMode;
    selected = (i >= 0 && i < MODE_COUNT && MODE_OPEN[i]) ? initialMode : GameMode::Duel;

    // ログインしていれば段位を取り直す（試合から戻ってきたときも。B2b）
    PlayerAccount::Get().RefreshMe(10.0f);
}

void TitleScene::MoveSelection(int dir)
{
    int i = (int)selected;
    for (int step = 0; step < MODE_COUNT; ++step)
    {
        i += dir;
        if (i < 0 || i >= MODE_COUNT) return;   // 端で止まる（一周はしない）
        if (MODE_OPEN[i]) { selected = (GameMode)i; return; }
    }
}

void TitleScene::Update(float dt, Graphics& g)
{
    time += dt;
    stage.Update(dt);   // 背景の試合は、設定画面を開いている間も流し続ける

    // ログインが切れた・ログアウトした・削除した、の知らせを右上に6秒出す（B2b）
    const std::string n = PlayerAccount::Get().TakeNotice();
    if (!n.empty()) { notice = n; noticeLeft = 6.0f; }
    if (noticeLeft > 0.0f) noticeLeft -= dt;
    // タイトルにいる間は30秒ごとにログインを確かめる。別の場所でログインしたら、ここで知らせが出る（B2c）
    PlayerAccount::Get().RefreshMe(30.0f);

    // ← →（A・D）を押した瞬間に、選べるモードの中で1つ動かす。
    // ほかの窓で押したキーで動かないよう、ゲームの窓が前にあるときだけ見る
    const bool front = (GetForegroundWindow() == Input::GetWindow());

    // さわったか：カーソルが動いた・キーを押した・クリックした（ゲームの窓が前にあるときだけ）。設定画面を開いている間もさわっていることにする。
    // 15秒さわらなければメニューを薄くし、さわったらすぐ戻す。薄い間の操作は戻すだけにする（下の asleep）
    const bool asleep = (menuAlpha < 0.5f);
    bool active = options.IsOpen();
    float mx = 0.0f, my = 0.0f;
    if (front && UiParts::CursorToHud(mx, my))
    {
        if (fabsf(mx - prevMouseX) + fabsf(my - prevMouseY) > 2.0f) active = true;
        prevMouseX = mx;
        prevMouseY = my;
    }
    if (front && (!Input::TextEvents().empty() || Input::KeyDown(VK_LBUTTON) || Input::KeyDown(VK_RBUTTON))) active = true;
    idleTime = active ? 0.0f : idleTime + dt;
    if (idleTime >= IDLE_SEC) menuAlpha = (std::max)(0.0f, menuAlpha - dt / FADE_OUT);
    else                      menuAlpha = (std::min)(1.0f, menuAlpha + dt / FADE_IN);

    // ESC で設定画面を開け閉めする（N2b）。開いている間はタイトルの操作を止め、
    // 閉じた後に押したままのキーやクリックで、モードが動いたり試合が始まったりしないようにする
    if (front) options.Update(audio);
    if (options.IsOpen())
    {
        prevLeft = prevRight = true;
        prevConfirm = true;
        return;
    }
    // メニューが薄い間は、さわってもメニューを戻すだけ（いきなりモードが動いたり、試合が始まったりしないように）
    if (asleep)
    {
        prevLeft = prevRight = true;
        prevConfirm = true;
        return;
    }

    const bool left = front && (Input::KeyDown(VK_LEFT) || Input::KeyDown('A'));
    const bool right = front && (Input::KeyDown(VK_RIGHT) || Input::KeyDown('D'));
    if (left && !prevLeft) MoveSelection(-1);
    if (right && !prevRight) MoveSelection(+1);
    prevLeft = left;
    prevRight = right;

    // カーソルが選べるカードに乗ったら、そのモードを選ぶ
    const int hover = front ? HoveredCard() : -1;
    if (hover >= 0 && MODE_OPEN[hover]) selected = (GameMode)hover;

    // クリック・Enter・Space のどれでも開始。前の画面から押しっぱなしのキーでは始めない。
    // 準備中のカードの上でクリックしたときは始めない（選んだつもりと違うモードの試合になるため）
    const bool down = UiParts::ConfirmHeld();
    const bool pressed = gate.Update(dt, down) && !prevConfirm;
    prevConfirm = down;
    if (pressed)
    {
        const bool clickedClosed = Input::KeyDown(VK_LBUTTON) && hover >= 0 && !MODE_OPEN[hover];
        // 右上のボタンをクリックしたときは、マッチングではなくアカウントの画面へ（B2b）
        if (Input::KeyDown(VK_LBUTTON) && front && HoveredAccount())
        {
            toAccount = true;
            finished = true;
        }
        // 右下のボタンをクリックしたときは、マッチングではなく接続診断へ（N1）
        else if (Input::KeyDown(VK_LBUTTON) && front && HoveredDiag())
        {
            toDiag = true;
            finished = true;
        }
        else if (!clickedClosed) finished = true;
    }
}

void TitleScene::Draw(Graphics& g)
{
    using namespace UiParts;
    stage.Draw(g);
    g.BeginHUD();

    // 背景の試合の上に、周りだけ暗くする影（真ん中は透ける）を重ねて、上と下の文字を読みやすくする。
    // メニューが薄い間は影も軽くする。場面のつなぎ目では真っ暗まで落とす
    const float m = menuAlpha;
    g.HudVignette(Rgba(0.0f, 0.0f, 0.0f, 0.5f + 0.4f * m));
    const float dim = 1.0f - (1.0f - 0.15f * m) * (1.0f - stage.Darkness());
    g.HudFillScreen(Rgba(0.0f, 0.0f, 0.0f, dim));
    // 下の帯：下へ行くほど暗くして、カードと案内の下地にする（細い帯を重ねて、段が見えないようにする）。
    // 16:9 でない窓でも余りまで覆うよう、横は画面の外まで、いちばん下の帯は下の外まで描く
    for (int i = 0; i < 24; ++i)
    {
        const float t = (i + 1) / 24.0f;
        const float h = (i == 23) ? 400.0f : 12.0f;
        g.HudRect(-SCREEN_W, 432.0f + 12.0f * i, SCREEN_W * 3.0f, h, Rgba(0.0f, 0.0f, 0.0f, 0.6f * t * m));
    }

    // ロゴは薄い間も半分は残す（何の画面か分かるように）
    CenterText(g, UiText::GAME_TITLE, 45.0f, Fade(Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.5f + 0.5f * m), 2.6f);

    // モードのカード（下）。選んでいるカードは明るい縁で囲み、準備中のカードは暗くする。
    // 下の一文は勝ち方。数はサーバーと同じ表（RuleOf）から取る
    const PlayerAccount& acc = PlayerAccount::Get();
    const float cardY = CardY();
    const float cardH = CardH();
    for (int i = 0; i < MODE_COUNT; ++i)
    {
        const GameMode gm = (GameMode)i;
        const float x = CardX(i);
        const bool sel = (gm == selected);
        const float a = MODE_OPEN[i] ? 1.0f : 0.4f;   // 乗算済みアルファなので色にも掛ける

        if (sel) g.HudRect(x - 3.0f, cardY - 3.0f, CARD_W + 6.0f, cardH + 6.0f, Fade(Rgba(1.0f, 0.85f, 0.4f, 1.0f), m));
        g.HudRect(x, cardY, CARD_W, cardH, Fade(Rgba(0.0f, 0.0f, 0.0f, sel ? 0.8f : 0.45f), m));

        const std::string name = UiText::ModeName(gm);
        const float nameW = g.HudMeasure(name, 0.9f).x;
        g.HudText(name, x + (CARD_W - nameW) * 0.5f, cardY + 4.0f, Fade(Rgba(a, a, a, a), m), 0.9f);

        const std::string sub = MODE_OPEN[i] ? UiText::RoundsToWin(RuleOf(gm).roundsToWin) : UiText::MODE_SOON;
        const float subW = g.HudMeasure(sub, 0.6f).x;
        g.HudText(sub, x + (CARD_W - subW) * 0.5f, cardY + 47.0f, Fade(Rgba(0.6f * a, 0.65f * a, 0.75f * a, a), m), 0.6f);

        // ログインしていれば3行目に、そのモードの段位（判定中なら残りの試合数）。読めていなければ「－」（B2b）
        if (acc.LoggedIn())
        {
            const PlayerAccount::ModeInfo& info = acc.Mode(i);
            const std::string rank = !acc.HasMe() ? std::string(UiText::TIER_UNKNOWN)
                : info.placementsLeft > 0 ? UiText::PlacementShort(info.placementsLeft) : UiText::TierText(info.tier, info.division);
            const float rankW = g.HudMeasure(rank, 0.55f).x;
            g.HudText(rank, x + (CARD_W - rankW) * 0.5f, cardY + 80.0f, Fade(Rgba(1.0f * a, 0.85f * a, 0.4f * a, a), m), 0.55f);
        }
    }

    // 選べるモードが2つ以上あるときだけ、選び方を出す
    if (OpenModeCount() >= 2)
        CenterText(g, UiText::MODE_HINT, 596.0f, Fade(Rgba(0.6f, 0.65f, 0.75f, 1.0f), m), 0.7f);

    // 開始の案内はゆっくり点滅させ、置いてあるだけの画面でも目を引くようにする（メニューが薄い間も出す）。
    // 乗算済みアルファなので色にも a を掛ける（a だけ下げても暗くならない）
    float a = 0.55f + 0.45f * sinf(time * 3.0f);
    CenterText(g, UiText::TITLE_START, 636.0f,
        Rgba(1.0f * a, 0.85f * a, 0.4f * a, a), 0.9f);

    // 左上に、ESC で開くもの（オプションと操作方法）。右上のアカウントのボタンと高さをそろえる
    g.HudText(UiText::TITLE_ESC_HINT, 30.0f, ACC_Y + 4.0f, Fade(Rgba(0.6f, 0.65f, 0.75f, 1.0f), m), 0.6f);

    // 接続診断のボタン。カーソルが乗ったら明るくする
    const bool hot = (GetForegroundWindow() == Input::GetWindow()) && HoveredDiag();
    g.HudRect(DIAG_X, DIAG_Y, DIAG_W, DIAG_H, Fade(Rgba(0.0f, 0.0f, 0.0f, hot ? 0.8f : 0.45f), m));
    const float labelW = g.HudMeasure(UiText::DIAG_TITLE, 0.6f).x;
    g.HudText(UiText::DIAG_TITLE, DIAG_X + (DIAG_W - labelW) * 0.5f, DIAG_Y + 2.0f,
        Fade(hot ? Rgba(1.0f, 0.85f, 0.4f, 1.0f) : Rgba(0.8f, 0.82f, 0.88f, 1.0f), m), 0.6f);

    // アカウントのボタン（右上。B2b）。ログインしていれば表示名、していなければ「ログイン / 新規登録」
    const bool accHot = (GetForegroundWindow() == Input::GetWindow()) && HoveredAccount();
    g.HudRect(ACC_X, ACC_Y, ACC_W, ACC_H, Fade(Rgba(0.0f, 0.0f, 0.0f, accHot ? 0.8f : 0.45f), m));
    const std::string accLabel = acc.LoggedIn() ? acc.DisplayName() : std::string(UiText::ACC_BUTTON);
    const float accW = g.HudMeasure(accLabel, 0.6f).x;
    g.HudText(accLabel, ACC_X + (ACC_W - accW) * 0.5f, ACC_Y + 4.0f,
        Fade(accHot ? Rgba(1.0f, 0.85f, 0.4f, 1.0f) : Rgba(0.8f, 0.82f, 0.88f, 1.0f), m), 0.6f);
    // 知らせはボタンの下に右寄せで。最後の1秒で薄くする
    if (noticeLeft > 0.0f)
    {
        const float na = (std::min)(1.0f, noticeLeft) * m;
        const float nw = g.HudMeasure(notice, 0.5f).x;
        g.HudText(notice, ACC_X + ACC_W - nw, ACC_Y + ACC_H + 8.0f, Rgba(0.6f * na, 0.65f * na, 0.75f * na, na), 0.5f);
    }

    options.Draw(g);   // ESC の設定画面（閉じていれば何も描かない。N2b）

    g.EndHUD();
}

SceneType TitleScene::GetNextScene() const
{
    if (toAccount) return SceneType::Account;
    return toDiag ? SceneType::Diagnostics : SceneType::Matchmaking;
}
