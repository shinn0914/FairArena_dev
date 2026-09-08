/**
 * @file OptionsOverlay.cpp
 * @brief OptionsOverlay の実装。描画は既存の HUD API をそのまま使う。
 */
#include "OptionsOverlay.h"
#include "Graphics.h"
#include "AudioManager.h"
#include "GameSettings.h"
#include "Input.h"
#include <Windows.h>
#include <cstdio>

namespace
{
    // HUD は 1280x720 基準。パネルとスライダーの配置(px)
    constexpr float PANEL_X = 390.0f, PANEL_Y = 200.0f;
    constexpr float PANEL_W = 500.0f, PANEL_H = 260.0f;
    constexpr float BAR_X = 430.0f, BAR_W = 380.0f, BAR_H = 12.0f;
    constexpr float BAR_Y[2] = { 300.0f, 380.0f };
    constexpr float KNOB_W = 12.0f, KNOB_H = 28.0f;
    constexpr float GRAB_PAD = 14.0f;   ///< 掴み判定を上下左右に広げる余裕(px)

    /// @brief SpriteBatch 既定は乗算済みアルファ。rgb に a を掛けて渡す。
    DirectX::XMVECTORF32 RGBA(float r, float g, float b, float a)
    {
        DirectX::XMVECTORF32 c;
        c.f[0] = r * a; c.f[1] = g * a; c.f[2] = b * a; c.f[3] = a;
        return c;
    }

    /// @brief カーソル位置を HUD の 1280x720 座標へ直す。
    ///        クライアントサイズが違っても表示と当たり判定がずれない。
    bool CursorToHud(float& outX, float& outY)
    {
        HWND hwnd = Input::GetWindow();
        if (!hwnd) return false;

        POINT pt;
        if (!GetCursorPos(&pt)) return false;
        if (!ScreenToClient(hwnd, &pt)) return false;

        RECT rc;
        GetClientRect(hwnd, &rc);
        float w = (float)(rc.right - rc.left);
        float h = (float)(rc.bottom - rc.top);
        if (w <= 0.0f || h <= 0.0f) return false;

        outX = (float)pt.x * 1280.0f / w;
        outY = (float)pt.y * 720.0f / h;
        return true;
    }
}

float OptionsOverlay::GetNormalized(int index) const
{
    const auto& s = GameSettings::Get();
    if (index == 0)
        return (s.mouseSensitivity - GameSettings::SENS_MIN)
        / (GameSettings::SENS_MAX - GameSettings::SENS_MIN);
    return s.masterVolume;
}

void OptionsOverlay::SetNormalized(int index, float t)
{
    if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;

    auto& s = GameSettings::Get();
    if (index == 0)
        s.mouseSensitivity = GameSettings::SENS_MIN
        + t * (GameSettings::SENS_MAX - GameSettings::SENS_MIN);
    else
        s.masterVolume = t;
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
    bool  hasCursor = CursorToHud(mx, my);
    bool  lb = Input::KeyDown(VK_LBUTTON);

    // 押した瞬間だけ、どのスライダーを掴んだか決める
    if (hasCursor && lb && !prevLButton)
    {
        for (int i = 0; i < 2; ++i)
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

    // 画面全体を暗くして、開いていることを分かりやすくする
    g.HudRect(0, 0, 1280, 720, RGBA(0.0f, 0.0f, 0.0f, 0.45f));
    g.HudRect(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, RGBA(0.08f, 0.09f, 0.12f, 0.95f));

    g.HudText("OPTIONS", PANEL_X + 24, PANEL_Y + 18, RGBA(1, 1, 1, 1), 1.1f);
    g.HudText("ESC to close", PANEL_X + 24, PANEL_Y + PANEL_H - 42,
        RGBA(0.6f, 0.65f, 0.7f, 1.0f), 0.7f);

    const char* labels[2] = { "MOUSE SENSITIVITY", "VOLUME" };

    for (int i = 0; i < 2; ++i)
    {
        float t = GetNormalized(i);

        g.HudText(labels[i], BAR_X, BAR_Y[i] - 30,
            RGBA(0.80f, 0.85f, 0.90f, 1.0f), 0.75f);

        // 溝 → 現在値までの帯 → つまみ
        g.HudRect(BAR_X, BAR_Y[i], BAR_W, BAR_H, RGBA(0.20f, 0.22f, 0.26f, 1.0f));
        g.HudRect(BAR_X, BAR_Y[i], BAR_W * t, BAR_H, RGBA(0.25f, 0.70f, 1.00f, 1.0f));
        g.HudRect(BAR_X + BAR_W * t - KNOB_W * 0.5f,
            BAR_Y[i] + BAR_H * 0.5f - KNOB_H * 0.5f,
            KNOB_W, KNOB_H, RGBA(1, 1, 1, 1));

        // 生の感度は読めないので 0〜100 に直して見せる
        char buf[32];
        sprintf_s(buf, "%d", (int)(t * 100.0f + 0.5f));
        g.HudText(buf, BAR_X + BAR_W + 16, BAR_Y[i] - 8, RGBA(1, 1, 1, 1), 0.8f);
    }
}