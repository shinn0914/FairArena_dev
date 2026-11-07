#include "Scene/TitleScene.h"
#include "App/Input.h"
#include"UI/UiText.h"
#include <cmath>

namespace
{
    constexpr int MODE_COUNT = 3;

    /// @brief 人が選べるモード。2対2 と4人戦は step4c で開けた。
    ///        クライアントで開けるモードはここ1か所で決める（サーバー側は GameServer の SUPPORTED_MODES）
    constexpr bool MODE_OPEN[MODE_COUNT] = { true, true, true };

    // モードのカードの配置（HUD の 1280x720 座標）
    constexpr float CARD_W = 220.0f;
    constexpr float CARD_H = 84.0f;
    constexpr float CARD_GAP = 30.0f;
    constexpr float CARD_Y = 200.0f;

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
        if (my < CARD_Y || my > CARD_Y + CARD_H) return -1;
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

    /// @brief 選べるモードの数。2つ以上のときだけ「← → でモードを選ぶ」を出す
    int OpenModeCount()
    {
        int n = 0;
        for (bool open : MODE_OPEN) if (open) ++n;
        return n;
    }
}

TitleScene::TitleScene(Graphics& graphics, GameMode initialMode, AudioManager& audio)
    : audio(audio)
{
    // 前に選んだモードが今は選べない（開け閉めを変えた）ときは、1対1 に戻す
    const int i = (int)initialMode;
    selected = (i >= 0 && i < MODE_COUNT && MODE_OPEN[i]) ? initialMode : GameMode::Duel;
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

    // ← →（A・D）を押した瞬間に、選べるモードの中で1つ動かす。
    // ほかの窓で押したキーで動かないよう、ゲームの窓が前にあるときだけ見る
    const bool front = (GetForegroundWindow() == Input::GetWindow());

    // ESC で設定画面を開け閉めする（N2b）。開いている間はタイトルの操作を止め、
    // 閉じた後に押したままのキーやクリックで、モードが動いたり試合が始まったりしないようにする
    if (front) options.Update(audio);
    if (options.IsOpen())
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
        // 右下のボタンをクリックしたときは、マッチングではなく接続診断へ（N1）
        if (Input::KeyDown(VK_LBUTTON) && front && HoveredDiag())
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
    g.BeginHUD();

    CenterText(g, UiText::GAME_TITLE, 45.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 2.6f);

    // モードのカード。選んでいるカードは明るい縁で囲み、準備中のカードは暗くする。
    // 下の一文は勝ち方。数はサーバーと同じ表（RuleOf）から取る
    for (int i = 0; i < MODE_COUNT; ++i)
    {
        const GameMode m = (GameMode)i;
        const float x = CardX(i);
        const bool sel = (m == selected);
        const float a = MODE_OPEN[i] ? 1.0f : 0.4f;   // 乗算済みアルファなので色にも掛ける

        if (sel) g.HudRect(x - 3.0f, CARD_Y - 3.0f, CARD_W + 6.0f, CARD_H + 6.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f));
        g.HudRect(x, CARD_Y, CARD_W, CARD_H, Rgba(0.0f, 0.0f, 0.0f, sel ? 0.8f : 0.45f));

        const std::string name = UiText::ModeName(m);
        const float nameW = g.HudMeasure(name, 0.9f).x;
        g.HudText(name, x + (CARD_W - nameW) * 0.5f, CARD_Y + 4.0f, Rgba(a, a, a, a), 0.9f);

        const std::string sub = MODE_OPEN[i] ? UiText::RoundsToWin(RuleOf(m).roundsToWin) : UiText::MODE_SOON;
        const float subW = g.HudMeasure(sub, 0.6f).x;
        g.HudText(sub, x + (CARD_W - subW) * 0.5f, CARD_Y + 47.0f, Rgba(0.6f * a, 0.65f * a, 0.75f * a, a), 0.6f);
    }

    ControlsPanel(g, 300.0f);

    // 選べるモードが2つ以上あるときだけ、選び方を出す
    if (OpenModeCount() >= 2)
        CenterText(g, UiText::MODE_HINT, 594.0f, Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.7f);

    // 開始の案内はゆっくり点滅させ、置いてあるだけの画面でも目を引くようにする。
    // 乗算済みアルファなので色にも a を掛ける（a だけ下げても暗くならない）
    float a = 0.55f + 0.45f * sinf(time * 3.0f);
    CenterText(g, UiText::TITLE_START, 640.0f,
        Rgba(1.0f * a, 0.85f * a, 0.4f * a, a), 0.9f);

    // 接続診断のボタン。カーソルが乗ったら明るくする
    const bool hot = (GetForegroundWindow() == Input::GetWindow()) && HoveredDiag();
    g.HudRect(DIAG_X, DIAG_Y, DIAG_W, DIAG_H, Rgba(0.0f, 0.0f, 0.0f, hot ? 0.8f : 0.45f));
    const float labelW = g.HudMeasure(UiText::DIAG_TITLE, 0.6f).x;
    g.HudText(UiText::DIAG_TITLE, DIAG_X + (DIAG_W - labelW) * 0.5f, DIAG_Y + 2.0f,
        hot ? Rgba(1.0f, 0.85f, 0.4f, 1.0f) : Rgba(0.8f, 0.82f, 0.88f, 1.0f), 0.6f);

    options.Draw(g);   // ESC の設定画面（閉じていれば何も描かない。N2b）

    g.EndHUD();
}

SceneType TitleScene::GetNextScene() const
{
    return toDiag ? SceneType::Diagnostics : SceneType::Matchmaking;
}
