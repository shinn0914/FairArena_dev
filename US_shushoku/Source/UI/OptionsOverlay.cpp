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
#include <Windows.h>
#include <cstdio>

namespace
{
    // HUD は 1280x720 基準。パネルとスライダーの配置(px)
    // 日本語のフォントは字が縦に大きく、行の下寄りに描かれる（倍率1.0で字の下端が y+54）。
    // ラベル・バー・数値・「ESC で閉じる」が重ならないよう、間隔を 110→130 に広げてパネルを伸ばした。
    // 「回線の数字を常に出す」の行を足すので、パネルを上へ 40px、下へ 40px 広げた（H）
    constexpr float PANEL_X = 340.0f, PANEL_Y = 60.0f;
    constexpr float PANEL_W = 600.0f, PANEL_H = 640.0f;
    constexpr float BAR_X = 380.0f, BAR_W = 520.0f, BAR_H = 14.0f;
    constexpr float BAR_Y[3] = { 220.0f, 350.0f, 480.0f };   ///< 130px 間隔
    constexpr int   SLIDER_COUNT = 3;
    constexpr float KNOB_W = 14.0f, KNOB_H = 30.0f;
    constexpr float GRAB_PAD = 16.0f;   ///< 掴み判定を上下左右に広げる余裕(px)
    constexpr float TOGGLE_Y = 570.0f;  ///< 「回線の数字を常に出す」の四角の上端（視野角の数値の下）
    constexpr float TOGGLE_BOX = 30.0f; ///< 四角の大きさ。押せるのは四角から文字の右端まで（BAR_W の幅）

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

void OptionsOverlay::Update(AudioManager& audio)
{
    // ESC の立ち上がりで開閉する
    bool esc = Input::KeyDown(VK_ESCAPE);
    if (esc && !prevEsc)
    {
        open = !open;
        Input::SetWantCapture(!open);   // 開いている間だけカーソルを返す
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

    // 押した瞬間だけ、どのスライダーを掴んだか決める
    if (hasCursor && lb && !prevLButton)
    {
        // 「回線の数字を常に出す」は押すたびに切り替える（H）
        if (mx >= BAR_X - GRAB_PAD && mx <= BAR_X + BAR_W + GRAB_PAD &&
            my >= TOGGLE_Y - GRAB_PAD && my <= TOGGLE_Y + TOGGLE_BOX + GRAB_PAD)
        {
            auto& s = GameSettings::Get();
            s.showNetStats = !s.showNetStats;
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
    g.HudRect(0, 0, 1280, 720, RGBA(0.0f, 0.0f, 0.0f, 0.45f));
    g.HudRect(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, RGBA(0.08f, 0.09f, 0.12f, 0.95f));

    g.HudText(UiText::OPTIONS, PANEL_X + 30, PANEL_Y + 26, RGBA(1, 1, 1, 1), 1.3f);
    g.HudText(UiText::OPTIONS_CLOSE, PANEL_X + 30, PANEL_Y + PANEL_H - 70,
        RGBA(0.6f, 0.65f, 0.7f, 1.0f), 0.8f);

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
            // 水平FOVで見せる。プレイヤーが他タイトルと比較するのはこの値
            float horiz = 2.0f * atanf(
                tanf(DirectX::XMConvertToRadians(s.fovDegrees) * 0.5f) * (1280.0f / 720.0f));
            sprintf_s(buf, "%d", (int)(DirectX::XMConvertToDegrees(horiz) + 0.5f));
        }
        else             sprintf_s(buf, "%d", (int)(t * 100.0f + 0.5f));
        g.HudText(buf, BAR_X, BAR_Y[i] + 18, RGBA(1, 1, 1, 1), 0.9f);
    }

    // 「回線の数字を常に出す」：四角は入っているとき青く塗る。文字は四角の右（下端をそろえる）
    g.HudRect(BAR_X, TOGGLE_Y, TOGGLE_BOX, TOGGLE_BOX, RGBA(0.20f, 0.22f, 0.26f, 1.0f));
    if (s.showNetStats)
        g.HudRect(BAR_X + 6, TOGGLE_Y + 6, TOGGLE_BOX - 12, TOGGLE_BOX - 12, RGBA(0.25f, 0.70f, 1.00f, 1.0f));
    g.HudText(UiText::OPT_NET_STATS, BAR_X + TOGGLE_BOX + 16, TOGGLE_Y - 16,
        RGBA(0.80f, 0.85f, 0.90f, 1.0f), 0.85f);
}