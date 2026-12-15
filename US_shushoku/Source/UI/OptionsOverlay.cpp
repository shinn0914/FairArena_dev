/**
 * @file OptionsOverlay.cpp
 * @brief OptionsOverlay の実装。描画は既存の HUD API をそのまま使う。
 */
#include "UI/OptionsOverlay.h"
#include "Render/Graphics.h"
#include "App/AudioManager.h"
#include "App/GameSettings.h"
#include "App/Input.h"
#include"UI/UiText.h"
#include "UI/UiParts.h"   // CursorToHud
#include "Network/RelayRoute.h"
#include <Windows.h>
#include <cstdio>

namespace
{
    // HUD は 1280x720 基準。パネルとスライダーの配置(px)
    // 日本語のフォントは字が縦に大きく、行の下寄りに描かれる（倍率1.0で字の下端が y+54）。
    // ラベル・バー・数値・「ESC で閉じる」が重ならないよう、間隔を 110→130 に広げてパネルを伸ばした。
    // 画面に出す数字の9行を右の列に置くので、パネルを横に広げ、スライダーは左の列にした（H2。S で Encryption を足した）
    constexpr float PANEL_X = 60.0f, PANEL_Y = 60.0f;
    constexpr float PANEL_W = 1160.0f, PANEL_H = 600.0f;
    // 見出しのタブ（オプション／操作方法）。右の列（表示・通信の経路）にぶつからない大きさにする。当たりは字のあるあたり
    constexpr float TAB_X[2] = { 90.0f, 360.0f };
    constexpr float TAB_Y = PANEL_Y + 26.0f, TAB_W = 240.0f, TAB_H = 60.0f;
    constexpr float TAB_SCALE = 1.1f;
    constexpr float BAR_X = 100.0f, BAR_W = 460.0f, BAR_H = 14.0f;
    constexpr float BAR_Y[3] = { 260.0f, 390.0f, 520.0f };   ///< 130px 間隔
    constexpr int   SLIDER_COUNT = 3;
    constexpr float KNOB_W = 14.0f, KNOB_H = 30.0f;
    constexpr float GRAB_PAD = 16.0f;   ///< 掴み判定を上下左右に広げる余裕(px)

    // 右の列：数字の名前（VALORANT と同じ英語）と、押すたびに出し方が変わるボタン
    // 右の列の上に「表示」〜「描画」の4行を足したので、数字の行を下げ、行の間隔を 46→41 に詰めた
    constexpr float STAT_X = 640.0f;          ///< 名前の左端
    constexpr float STAT_HEADER_Y = 234.0f;   ///< 見出しの y（字の下端が 1行目のボタンの少し上に来る）
    constexpr float STAT_ROW_Y = 284.0f;      ///< 1行目のボタンの上端
    constexpr float STAT_ROW_STEP = 41.0f;
    constexpr float MODE_X = 980.0f, MODE_W = 200.0f, MODE_H = 36.0f;   ///< ボタン
    constexpr float DISPLAY_ROW_Y = 66.0f;    ///< 右の列のいちばん上：表示（ウィンドウ／全画面）のボタンの上端
    constexpr float ROUTE_ROW_Y = 107.0f;     ///< その下：通信の経路のボタンの上端（N2b）
    constexpr float FIRING_ROW_Y = 148.0f;    ///< その下：シューティングエラーのボタンの上端
    constexpr float GRAPHICS_ROW_Y = 189.0f;  ///< その下：描画（きれい／速い）のボタンの上端
    // 左の列のいちばん下（「ESC で閉じる」の右）：試合から抜けるボタン（試合中だけ、版7）。右の列は数字の行で埋まっている
    constexpr float LEAVE_X = 330.0f, LEAVE_Y = 596.0f, LEAVE_W = 230.0f, LEAVE_H = 40.0f;
    constexpr unsigned long long LEAVE_CONFIRM_MS = 3000;   ///< 1回目を押してから、2回目を受け付ける間

    /// @brief SpriteBatch 既定は乗算済みアルファ。rgb に a を掛けて渡す。
    DirectX::XMVECTORF32 RGBA(float r, float g, float b, float a)
    {
        DirectX::XMVECTORF32 c;
        c.f[0] = r * a; c.f[1] = g * a; c.f[2] = b * a; c.f[3] = a;
        return c;
    }
}

float OptionsOverlay::GetNormalized(int index) const
{
    const auto& s = GameSettings::Get();
    if (index == 0)
        return (s.mouseSensitivity - GameSettings::SENS_MIN)
        / (GameSettings::SENS_MAX - GameSettings::SENS_MIN);
    if (index == 1) return s.masterVolume;
    return (s.fovDegrees - GameSettings::FOV_MIN)
        / (GameSettings::FOV_MAX - GameSettings::FOV_MIN);
}

void OptionsOverlay::SetNormalized(int index, float t)
{
    if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;

    auto& s = GameSettings::Get();
    if (index == 0)
        s.mouseSensitivity = GameSettings::SENS_MIN
        + t * (GameSettings::SENS_MAX - GameSettings::SENS_MIN);
    else if (index == 1)
        s.masterVolume = t;
    else
        s.fovDegrees = GameSettings::FOV_MIN
        + t * (GameSettings::FOV_MAX - GameSettings::FOV_MIN);
}

void OptionsOverlay::Open()
{
    if (open) return;
    open = true;
    prevLButton = true;             // 開いたクリック（まだ押している）を、画面の中のクリックにしない
    Input::SetWantCapture(false);   // 開いている間はカーソルを返す
}

void OptionsOverlay::Update(AudioManager& audio)
{
    // ESC の立ち上がりで開閉する
    bool esc = Input::KeyDown(VK_ESCAPE);
    if (esc && !prevEsc)
    {
        open = !open;
        Input::SetWantCapture(!open && captureWhenClosed);   // 開いている間だけカーソルを返す（タイトルはいつも返したまま）
        if (!open)
        {
            dragging = -1;
            GameSettings::Get().Save();   // 閉じたタイミングで保存する
        }
    }
    prevEsc = esc;

    if (!open) { prevLButton = false; return; }

    float mx = 0.0f, my = 0.0f;
    bool  hasCursor = UiParts::CursorToHud(mx, my);
    bool  lb = Input::KeyDown(VK_LBUTTON);

    // 見出しのタブを押した瞬間に、ページを切り替える
    if (hasCursor && lb && !prevLButton)
        for (int i = 0; i < 2; ++i)
            if (mx >= TAB_X[i] && mx <= TAB_X[i] + TAB_W && my >= TAB_Y && my <= TAB_Y + TAB_H) page = i;
    // 操作方法のページには、押せるものが無い
    if (page != 0)
    {
        dragging = -1;
        prevLButton = lb;
        return;
    }

    // 押した瞬間だけ、どのスライダーを掴んだか・どのボタンを押したかを決める
    if (hasCursor && lb && !prevLButton)
    {
        // 試合から抜ける（版7）。うっかり押さないよう、3秒の間にもう一度押したときだけ抜ける
        if (leaveEnabled && mx >= LEAVE_X && mx <= LEAVE_X + LEAVE_W && my >= LEAVE_Y && my <= LEAVE_Y + LEAVE_H)
        {
            const unsigned long long now = GetTickCount64();
            if (leaveLabel || (leaveArmedUntil != 0 && now <= leaveArmedUntil))
            {
                leaveRequested = true;
                leaveArmedUntil = 0;
                open = false;   // 閉じる。この後は GameScene が「抜けています」を出す
                dragging = -1;
                GameSettings::Get().Save();
            }
            else leaveArmedUntil = now + LEAVE_CONFIRM_MS;
        }
        // 表示は押すたびに ウィンドウ ↔ 全画面（ボーダーレス）。窓を変えるのは次のフレームの Window::SyncDisplayMode
        if (mx >= MODE_X && mx <= MODE_X + MODE_W && my >= DISPLAY_ROW_Y && my <= DISPLAY_ROW_Y + MODE_H)
        {
            auto& s = GameSettings::Get();
            s.displayMode = (s.displayMode == GameSettings::DISPLAY_BORDERLESS) ? GameSettings::DISPLAY_WINDOW : GameSettings::DISPLAY_BORDERLESS;
        }
        // 通信の経路は押すたびに 自動 ↔ いつも中継（N2b）。次につなぐときから効く
        if (mx >= MODE_X && mx <= MODE_X + MODE_W && my >= ROUTE_ROW_Y && my <= ROUTE_ROW_Y + MODE_H)
        {
            auto& s = GameSettings::Get();
            s.netRoute = (s.netRoute == GameSettings::ROUTE_AUTO) ? GameSettings::ROUTE_ALWAYS_RELAY : GameSettings::ROUTE_AUTO;
            RelayRoute::SetAlwaysRelay(s.netRoute == GameSettings::ROUTE_ALWAYS_RELAY);
        }
        // シューティングエラーは押すたびに 動く ↔ 動かない
        if (mx >= MODE_X && mx <= MODE_X + MODE_W && my >= FIRING_ROW_Y && my <= FIRING_ROW_Y + MODE_H)
        {
            auto& s = GameSettings::Get();
            s.firingError = !s.firingError;
        }
        // 描画は押すたびに きれい ↔ 速い。次のフレームから変わる
        if (mx >= MODE_X && mx <= MODE_X + MODE_W && my >= GRAPHICS_ROW_Y && my <= GRAPHICS_ROW_Y + MODE_H)
        {
            auto& s = GameSettings::Get();
            s.graphicsMode = s.FastGraphics() ? GameSettings::GRAPHICS_HIGH : GameSettings::GRAPHICS_FAST;
        }
        // 数字の出し方は押すたびに 出さない → 文字 → グラフ → 両方 → 出さない と変わる（H2）。
        // Encryption はグラフにする値が無いので、出さない ↔ 文字 だけ（S）
        for (int k = 0; k < GameSettings::STAT_COUNT; ++k)
        {
            const float rowY = STAT_ROW_Y + STAT_ROW_STEP * k;
            if (mx >= MODE_X && mx <= MODE_X + MODE_W && my >= rowY && my <= rowY + MODE_H)
            {
                auto& s = GameSettings::Get();
                const int modes = (k == GameSettings::STAT_ENCRYPTION) ? 2 : GameSettings::MODE_COUNT;
                s.statMode[k] = (unsigned char)((s.statMode[k] + 1) % modes);
            }
        }
        for (int i = 0; i < SLIDER_COUNT; ++i)
        {
            if (mx >= BAR_X - GRAB_PAD && mx <= BAR_X + BAR_W + GRAB_PAD &&
                my >= BAR_Y[i] - GRAB_PAD && my <= BAR_Y[i] + BAR_H + GRAB_PAD)
            {
                dragging = i;
                break;
            }
        }
    }
    if (!lb) dragging = -1;
    prevLButton = lb;

    // 掴んでいる間は溝の外へ出ても追従する（つまみを見失わない）
    if (dragging >= 0 && hasCursor)
    {
        SetNormalized(dragging, (mx - BAR_X) / BAR_W);
        if (dragging == 1) audio.SetMasterVolume(GameSettings::Get().masterVolume);
    }
}

void OptionsOverlay::Draw(Graphics& g)
{
    if (!open) return;

    const auto& s = GameSettings::Get();

    // 画面全体を暗くして、開いていることを分かりやすくする
    g.HudFillScreen(RGBA(0.0f, 0.0f, 0.0f, 0.45f));
    g.HudRect(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, RGBA(0.08f, 0.09f, 0.12f, 0.95f));

    // 見出しはタブ。見ているページは白で下に線、もう一方は灰色（クリックで切り替える）
    const char* tabs[2] = { UiText::OPTIONS, UiText::CONTROLS };
    for (int i = 0; i < 2; ++i)
    {
        const bool sel = (page == i);
        g.HudText(tabs[i], TAB_X[i], TAB_Y, sel ? RGBA(1, 1, 1, 1) : RGBA(0.45f, 0.5f, 0.55f, 1.0f), TAB_SCALE);
        if (sel) g.HudRect(TAB_X[i], TAB_Y + TAB_H + 4.0f, g.HudMeasure(tabs[i], TAB_SCALE).x, 4.0f, RGBA(0.25f, 0.70f, 1.00f, 1.0f));
    }
    g.HudText(UiText::OPTIONS_CLOSE, PANEL_X + 30, PANEL_Y + PANEL_H - 70,
        RGBA(0.6f, 0.65f, 0.7f, 1.0f), 0.8f);

    // 操作方法のページ：キーの一覧だけ（見出しはタブにあるので、枠の中には出さない）
    if (page == 1)
    {
        UiParts::ControlsPanel(g, 230.0f, false);
        return;
    }

    // 試合から抜ける（試合中だけ、版7）。1回押すと赤くなり、文字が確かめる文に変わる
    if (leaveEnabled)
    {
        const bool armed = leaveArmedUntil != 0 && GetTickCount64() <= leaveArmedUntil;
        g.HudRect(LEAVE_X, LEAVE_Y, LEAVE_W, LEAVE_H, armed ? RGBA(0.70f, 0.18f, 0.16f, 1.0f) : RGBA(0.30f, 0.16f, 0.16f, 1.0f));
        const char* label = leaveLabel ? leaveLabel : armed ? UiText::OPT_LEAVE_CONFIRM : UiText::OPT_LEAVE;
        float scale = 0.6f;
        float w = g.HudMeasure(label, scale).x;
        if (w > LEAVE_W - 12.0f) { scale *= (LEAVE_W - 12.0f) / w; w = LEAVE_W - 12.0f; }
        // 字の上下の真ん中は y から 倍率×33 下（表示のボタンと同じ置き方）
        g.HudText(label, LEAVE_X + (LEAVE_W - w) * 0.5f, LEAVE_Y + LEAVE_H * 0.5f - 33.0f * scale, RGBA(1, 1, 1, 1), scale);
    }

    const char* labels[3] = { UiText::OPT_SENSITIVITY, UiText::OPT_VOLUME, UiText::OPT_FOV };

    for (int i = 0; i < SLIDER_COUNT; ++i)
    {
        float t = GetNormalized(i);

        // ラベルはバーの上、数値はバーの下に置いて重ならないようにする
        g.HudText(labels[i], BAR_X, BAR_Y[i] - 60,
            RGBA(0.80f, 0.85f, 0.90f, 1.0f), 0.85f);

        g.HudRect(BAR_X, BAR_Y[i], BAR_W, BAR_H, RGBA(0.20f, 0.22f, 0.26f, 1.0f));
        g.HudRect(BAR_X, BAR_Y[i], BAR_W * t, BAR_H, RGBA(0.25f, 0.70f, 1.00f, 1.0f));
        g.HudRect(BAR_X + BAR_W * t - KNOB_W * 0.5f,
            BAR_Y[i] + BAR_H * 0.5f - KNOB_H * 0.5f,
            KNOB_W, KNOB_H, RGBA(1, 1, 1, 1));

        char buf[32];
        if (i == 1)      sprintf_s(buf, "%d%%", (int)(s.masterVolume * 100.0f + 0.5f));
        else if (i == 2)
        {
            // 水平FOVで見せる。プレイヤーが他タイトルと比較するのはこの値。
            // 横の視野は 16:9 で頭打ち（Camera::GetProjectionMatrixFov）なので、横長の画面でも 16:9 の値
            float aspect = g.GetAspectRatio();
            if (aspect > 16.0f / 9.0f) aspect = 16.0f / 9.0f;
            float horiz = 2.0f * atanf(
                tanf(DirectX::XMConvertToRadians(s.fovDegrees) * 0.5f) * aspect);
            sprintf_s(buf, "%d", (int)(DirectX::XMConvertToDegrees(horiz) + 0.5f));
        }
        else             sprintf_s(buf, "%d", (int)(t * 100.0f + 0.5f));
        g.HudText(buf, BAR_X, BAR_Y[i] + 18, RGBA(1, 1, 1, 1), 0.9f);
    }

    // 右の列のいちばん上：表示（ウィンドウ／全画面）。全画面の名前は長いので、ボタンに収まるよう字を縮める
    g.HudText(UiText::OPT_DISPLAY, STAT_X, DISPLAY_ROW_Y - 5, RGBA(0.80f, 0.85f, 0.90f, 1.0f), 0.75f);
    const bool borderless = s.displayMode == GameSettings::DISPLAY_BORDERLESS;
    g.HudRect(MODE_X, DISPLAY_ROW_Y, MODE_W, MODE_H, borderless ? RGBA(0.16f, 0.42f, 0.66f, 1.0f)
        : RGBA(0.20f, 0.22f, 0.26f, 1.0f));
    const char* display = UiText::DisplayModeName(borderless);
    float displayScale = 0.6f;
    float displayW = g.HudMeasure(display, displayScale).x;
    if (displayW > MODE_W - 12.0f) { displayScale *= (MODE_W - 12.0f) / displayW; displayW = MODE_W - 12.0f; }
    // 字の上下の真ん中は y から 倍率×33 下（0.6 倍で、ほかのボタンの y-2 と同じ）。縮めてもボタンの真ん中に来るようにする
    g.HudText(display, MODE_X + (MODE_W - displayW) * 0.5f, DISPLAY_ROW_Y + MODE_H * 0.5f - 33.0f * displayScale,
        RGBA(1, 1, 1, 1), displayScale);

    // その下：通信の経路（N2b）。自動で中継へ切り替えた後は、そう添える
    g.HudText(UiText::OPT_ROUTE, STAT_X, ROUTE_ROW_Y - 5, RGBA(0.80f, 0.85f, 0.90f, 1.0f), 0.75f);
    const bool relay = RelayRoute::AlwaysRelay();
    g.HudRect(MODE_X, ROUTE_ROW_Y, MODE_W, MODE_H, relay ? RGBA(0.16f, 0.42f, 0.66f, 1.0f)
        : RGBA(0.20f, 0.22f, 0.26f, 1.0f));
    const char* route = UiText::RouteName(relay, RelayRoute::Switched());
    const float routeW = g.HudMeasure(route, 0.6f).x;
    g.HudText(route, MODE_X + (MODE_W - routeW) * 0.5f, ROUTE_ROW_Y - 2, RGBA(1, 1, 1, 1), 0.6f);

    // その下：シューティングエラー（走り・跳び・撃ったときに照準が開くか）
    g.HudText(UiText::OPT_FIRING_ERROR, STAT_X, FIRING_ROW_Y - 5, RGBA(0.80f, 0.85f, 0.90f, 1.0f), 0.75f);
    g.HudRect(MODE_X, FIRING_ROW_Y, MODE_W, MODE_H, s.firingError ? RGBA(0.16f, 0.42f, 0.66f, 1.0f)
        : RGBA(0.20f, 0.22f, 0.26f, 1.0f));
    const char* firing = UiText::FiringErrorName(s.firingError);
    const float firingW = g.HudMeasure(firing, 0.6f).x;
    g.HudText(firing, MODE_X + (MODE_W - firingW) * 0.5f, FIRING_ROW_Y - 2, RGBA(1, 1, 1, 1), 0.6f);

    // その下：描画（きれい／速い）
    g.HudText(UiText::OPT_GRAPHICS, STAT_X, GRAPHICS_ROW_Y - 5, RGBA(0.80f, 0.85f, 0.90f, 1.0f), 0.75f);
    g.HudRect(MODE_X, GRAPHICS_ROW_Y, MODE_W, MODE_H, s.FastGraphics() ? RGBA(0.16f, 0.42f, 0.66f, 1.0f)
        : RGBA(0.20f, 0.22f, 0.26f, 1.0f));
    const char* graphics = UiText::GraphicsName(s.FastGraphics());
    const float graphicsW = g.HudMeasure(graphics, 0.6f).x;
    g.HudText(graphics, MODE_X + (MODE_W - graphicsW) * 0.5f, GRAPHICS_ROW_Y - 2, RGBA(1, 1, 1, 1), 0.6f);

    // 右の列：画面に出す数字（H2）。名前は画面に出るのと同じ英語、出し方は日本語
    g.HudText(UiText::OPT_STATS, STAT_X, STAT_HEADER_Y, RGBA(0.60f, 0.65f, 0.70f, 1.0f), 0.7f);
    for (int k = 0; k < GameSettings::STAT_COUNT; ++k)
    {
        const float rowY = STAT_ROW_Y + STAT_ROW_STEP * k;
        g.HudText(UiText::StatName(k), STAT_X, rowY - 2, RGBA(0.85f, 0.9f, 0.95f, 1.0f), 0.6f);

        const bool shown = s.statMode[k] != GameSettings::MODE_HIDE;
        g.HudRect(MODE_X, rowY, MODE_W, MODE_H, shown ? RGBA(0.16f, 0.42f, 0.66f, 1.0f)
            : RGBA(0.20f, 0.22f, 0.26f, 1.0f));
        const char* mode = UiText::StatModeName(s.statMode[k]);
        const float w = g.HudMeasure(mode, 0.6f).x;
        g.HudText(mode, MODE_X + (MODE_W - w) * 0.5f, rowY - 2, RGBA(1, 1, 1, 1), 0.6f);
    }
}