/**
 * @file NetStatusHud.cpp
 * @brief NetStatusHud の実装。描画は既存の HUD API をそのまま使う。
 */
#include "UI/NetStatusHud.h"
#include "Render/Graphics.h"
#include "UI/UiText.h"
#include "UI/UiParts.h"
#include <string>

void NetStatusHud::Update(float dt, const NetworkManager::NetStats& s)
{
    stats = s;
    const bool bad[ITEM_COUNT] =
    {
        s.valid && s.rttMs >= PING_WARN_MS,
        s.valid && s.jitterMs >= JITTER_WARN_MS,
        s.valid && s.downLossPct >= LOSS_WARN_PCT,
        s.valid && s.upLossPct >= LOSS_WARN_PCT,
    };
    for (int i = 0; i < ITEM_COUNT; ++i)
    {
        if (bad[i]) { overSec[i] += dt; underSec[i] = 0.0f; }
        else { underSec[i] += dt; overSec[i] = 0.0f; }
        if (!warn[i] && overSec[i] >= SHOW_AFTER_SEC) warn[i] = true;
        if (warn[i] && underSec[i] >= HIDE_AFTER_SEC) warn[i] = false;
    }
}

void NetStatusHud::Draw(Graphics& g, bool alwaysShow) const
{
    if (!stats.valid) return;

    const std::string text[ITEM_COUNT] =
    {
        UiText::NetMs(UiText::NET_PING, (int)stats.rttMs),
        UiText::NetMs(UiText::NET_JITTER, (int)(stats.jitterMs + 0.5)),
        UiText::NetPct(UiText::NET_DOWN_LOSS, (int)(stats.downLossPct + 0.5)),
        UiText::NetPct(UiText::NET_UP_LOSS, (int)stats.upLossPct),
    };

    // キルの表示と同じ大きさの行。警告は橙、出しっぱなしのときの普通の行は暗い地。
    // 色は乗算済みアルファ（橙は r、g、b に a=0.9 を掛けてある）
    const float x = 20.0f, h = 30.0f, step = 36.0f, scale = 0.5f;
    float y = 16.0f;
    auto row = [&](const std::string& t, bool warning)
        {
            const float w = g.HudMeasure(t, scale).x + 24.0f;
            g.HudRect(x, y, w, h, warning ? UiParts::Rgba(0.74f, 0.43f, 0.11f, 0.9f)
                : UiParts::Rgba(0.0f, 0.0f, 0.0f, 0.45f));
            g.HudText(t, x + 12.0f, y + 1.0f, warning ? UiParts::Rgba(1.0f, 1.0f, 1.0f, 1.0f)
                : UiParts::Rgba(0.8f, 0.85f, 0.9f, 1.0f), scale);
            y += step;
        };

    for (int i = 0; i < ITEM_COUNT; ++i)
        if (alwaysShow || warn[i]) row(text[i], warn[i]);

    // 公平のための遅延は警告にしない。回線が悪いのではなく、公平のために足している分なので
    if (alwaysShow) row(UiText::NetMs(UiText::NET_FAIR_DELAY, (int)stats.atdDelayMs), false);
}