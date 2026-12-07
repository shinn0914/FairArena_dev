/**
 * @file UiParts.h
 * @brief タイトル・マッチング・結果の画面で共通に使う、HUD の小さな部品。
 *        描く部品は Graphics::BeginHUD と EndHUD の間で呼ぶこと。
 *        画面に出す文字列は UiText.h から取る。
 */
#pragma once
#include <string>
#include "Render/Graphics.h"
#include "App/Input.h"
#include "UI/UiText.h"

namespace UiParts
{
    constexpr float SCREEN_W = 1280.0f;   ///< HUD の座標は 1280x720 の窓に合わせてある

    /// @brief HudText / HudRect の色。SpriteBatch は乗算済みアルファで混ぜるので、
    ///        薄くしたいときは r、g、b にも a を掛けること。
    inline DirectX::XMVECTORF32 Rgba(float r, float g, float b, float a)
    {
        DirectX::XMVECTORF32 c = { { { r, g, b, a } } };
        return c;
    }

    /// @brief 文字を画面の左右の真ん中に描く。
    inline void CenterText(Graphics& g, const std::string& text, float y,
        DirectX::XMVECTORF32 color, float scale)
    {
        DirectX::XMFLOAT2 size = g.HudMeasure(text, scale);
        g.HudText(text, (SCREEN_W - size.x) * 0.5f, y, color, scale);
    }

    /// @brief 操作の説明の枠。GameScene と OptionsOverlay が読むキーをそのまま並べているので、
    ///        そちらを変えたらこちらも合わせること。
    /// @param top      枠の上端の y
    /// @param heading  枠の中に「操作方法」の見出しを出すか（オプションの画面では、タブが見出しなので出さない）
    inline void ControlsPanel(Graphics& g, float top, bool heading = true)
    {
        static const char* const rows[][2] =
        {
            { UiText::KEY_MOVE,    UiText::ACT_MOVE    },
            { UiText::KEY_AIM,     UiText::ACT_AIM     },
            { UiText::KEY_SHOOT,   UiText::ACT_SHOOT   },
            { UiText::KEY_RELOAD,  UiText::ACT_RELOAD  },
            { UiText::KEY_JUMP,    UiText::ACT_JUMP    },
            { UiText::KEY_OPTIONS, UiText::ACT_OPTIONS },
        };
        const int   count = 6;
        const float rowH = 36.0f;
        const float w = 480.0f;
        const float x = (SCREEN_W - w) * 0.5f;
        const float head = heading ? 60.0f : 20.0f;   // 1行目より上の高さ
        const float h = head + rowH * count + 8.0f;

        g.HudRect(x, top, w, h, Rgba(0.0f, 0.0f, 0.0f, 0.45f));
        if (heading) g.HudText(UiText::CONTROLS, x + 24.0f, top + 14.0f, Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.7f);
        for (int i = 0; i < count; ++i)
        {
            float y = top + head + rowH * i;
            g.HudText(rows[i][0], x + 40.0f, y, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 0.75f);
            g.HudText(rows[i][1], x + 270.0f, y, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.75f);
        }
    }

    /// @brief カーソル位置を HUD の 1280x720 座標へ直す。
    ///        HUD は画面に縦横比を変えずに収めて真ん中に置く（Graphics::HudFit）ので、同じ式で戻す。
    ///        ウィンドウ・全画面・16:9 でない大きさでも、表示と当たり判定がずれない。
    ///        （オプションの画面にあったものを、タイトルのモード選びでも使うのでここへ移した）
    inline bool CursorToHud(float& outX, float& outY)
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

        float scale, offsetX, offsetY;
        Graphics::HudFit(w, h, scale, offsetX, offsetY);
        outX = ((float)pt.x - offsetX) / scale;
        outY = ((float)pt.y - offsetY) / scale;
        return true;
    }

    /// @brief メニューの画面で決定に使うキーのどれかが押されているか。ただし、
    ///        ゲームの窓が前にあるときだけ。Input::KeyDown はほかの窓でのキーとクリックも
    ///        拾い、スライドも同じ PC で動いているので、そうしないとスライドへの
    ///        クリックで試合が始まってしまう。
    inline bool ConfirmHeld()
    {
        if (GetForegroundWindow() != Input::GetWindow()) return false;
        return Input::KeyDown(VK_RETURN) || Input::KeyDown(VK_SPACE)
            || Input::KeyDown(VK_LBUTTON);
    }

    /**
     * @brief 押しっぱなしのキーを、新しい1回の押下に変える。
     *        Input::KeyDown は今キーが押されているかを返すので、1つの画面を抜けた
     *        Enter が、次の画面でも決定になってしまう。この関門は、画面が出てから
     *        MIN_AGE 経ち、決定のキーが全部離されてから初めて開く。
     */
    struct PressGate
    {
        static constexpr float MIN_AGE = 0.3f;
        float age = 0.0f;
        bool  armed = false;

        /// @return 新しく押されたフレームで true
        bool Update(float dt, bool down)
        {
            age += dt;
            if (!armed)
            {
                if (!down && age >= MIN_AGE) armed = true;
                return false;
            }
            return down;
        }
    };
}
