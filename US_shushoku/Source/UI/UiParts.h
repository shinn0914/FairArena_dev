/**
 * @file UiParts.h
 * @brief Small HUD helpers shared by the title, matchmaking and result screens.
 *        Call the drawing helpers between Graphics::BeginHUD and EndHUD.
 *        Strings shown on screen come from UiText.h.
 */
#pragma once
#include <string>
#include "Render/Graphics.h"
#include "App/Input.h"
#include "UI/UiText.h"

namespace UiParts
{
    constexpr float SCREEN_W = 1280.0f;   ///< HUD space matches the 1280x720 window

    /// @brief A colour for HudText / HudRect. SpriteBatch blends premultiplied
    ///        alpha, so to fade something scale r, g and b by a as well.
    inline DirectX::XMVECTORF32 Rgba(float r, float g, float b, float a)
    {
        DirectX::XMVECTORF32 c = { { { r, g, b, a } } };
        return c;
    }

    /// @brief Draw text centred horizontally on the screen.
    inline void CenterText(Graphics& g, const std::string& text, float y,
        DirectX::XMVECTORF32 color, float scale)
    {
        DirectX::XMFLOAT2 size = g.HudMeasure(text, scale);
        g.HudText(text, (SCREEN_W - size.x) * 0.5f, y, color, scale);
    }

    /// @brief The controls panel. Lists exactly the keys GameScene and
    ///        OptionsOverlay read, so keep it in step with them.
    /// @param top  y of the panel's top edge
    inline void ControlsPanel(Graphics& g, float top)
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
        const float h = 60.0f + rowH * count + 8.0f;

        g.HudRect(x, top, w, h, Rgba(0.0f, 0.0f, 0.0f, 0.45f));
        g.HudText(UiText::CONTROLS, x + 24.0f, top + 14.0f, Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.7f);
        for (int i = 0; i < count; ++i)
        {
            float y = top + 60.0f + rowH * i;
            g.HudText(rows[i][0], x + 40.0f, y, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 0.75f);
            g.HudText(rows[i][1], x + 270.0f, y, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.75f);
        }
    }

    /// @brief Any of the keys that confirm on a menu screen, but only while
    ///        the game window is in front. Input::KeyDown also sees keys and
    ///        clicks made in other windows, and the slides run on the same PC:
    ///        a click on them would otherwise start a match.
    inline bool ConfirmHeld()
    {
        if (GetForegroundWindow() != Input::GetWindow()) return false;
        return Input::KeyDown(VK_RETURN) || Input::KeyDown(VK_SPACE)
            || Input::KeyDown(VK_LBUTTON);
    }

    /**
     * @brief Turns a held key into a single fresh press.
     *        Input::KeyDown reports whether a key is down right now, so the
     *        Enter that leaves one screen would also confirm the next one.
     *        The gate opens only once the screen has been up for MIN_AGE and
     *        every confirm key has been let go.
     */
    struct PressGate
    {
        static constexpr float MIN_AGE = 0.3f;
        float age = 0.0f;
        bool  armed = false;

        /// @return true on the frame a fresh press arrives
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
