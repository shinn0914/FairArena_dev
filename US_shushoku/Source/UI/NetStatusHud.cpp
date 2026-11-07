/**
 * @file NetStatusHud.cpp
 * @brief NetStatusHud の実装。描画は既存の HUD API をそのまま使う。
 *        色は乗算済みアルファ（薄い色は r、g、b に a を掛けてある）。
 */
#include "UI/NetStatusHud.h"
#include "Render/Graphics.h"
#include "UI/UiText.h"
#include "UI/UiParts.h"
#include "Network/RelayRoute.h"
#include <cstdio>

namespace
{
    // Encryption は文字だけ（出していればいつも文字、グラフは描かない）
    bool HasText(int stat, int mode)
    {
        if (stat == GameSettings::STAT_ENCRYPTION) return mode != GameSettings::MODE_HIDE;
        return mode == GameSettings::MODE_TEXT || mode == GameSettings::MODE_BOTH;
    }
    bool HasGraph(int stat, int mode)
    {
        if (stat == GameSettings::STAT_ENCRYPTION) return false;
        return mode == GameSettings::MODE_GRAPH || mode == GameSettings::MODE_BOTH;
    }
}

void NetStatusHud::Update(float dt, const NetworkManager::NetStats& s, bool live)
{
    stats = s;
    liveMs = live ? liveMs + dt * 1000.0 : 0.0;
    if (!s.valid) return;   // この接続で測り始めるまで何も出さない

    // 今の段階。Network Problem は、行きと帰りの多いほうのロスと、ラウンド中に届かない時間で決める
    const double maxLoss = (s.inLossPct > s.outLossPct) ? s.inLossPct : s.outLossPct;
    int target[WARN_COUNT] =
    {
        StatLevel(GameSettings::STAT_NETWORK_RTT, s.rttMs),
        StatLevel(GameSettings::STAT_PACKET_LOSS, maxLoss),
        StatLevel(GameSettings::STAT_CLIENT_FPS, s.clientFps),
        StatLevel(GameSettings::STAT_SERVER_TICK_RATE, s.serverTickRate),
    };
    const double silentMs = (s.stateAgeMs < liveMs) ? s.stateAgeMs : liveMs;
    const bool stalled = live && silentMs >= STALL_CRIT_MS;
    if (stalled) target[WARN_NETWORK] = 2;

    for (int i = 0; i < WARN_COUNT; ++i)
    {
        if (target[i] > shown[i]) { raiseSec[i] += dt; lowerSec[i] = 0.0f; }
        else if (target[i] < shown[i]) { lowerSec[i] += dt; raiseSec[i] = 0.0f; }
        else { raiseSec[i] = 0.0f; lowerSec[i] = 0.0f; }
        if (raiseSec[i] >= SHOW_AFTER_SEC || lowerSec[i] >= HIDE_AFTER_SEC)
        {
            shown[i] = target[i];
            raiseSec[i] = 0.0f;
            lowerSec[i] = 0.0f;
        }
    }
    // 届かないときは画面の動きが止まって見えるので、2秒待たずに出す
    if (stalled) shown[WARN_NETWORK] = 2;

    // グラフの点
    sampleSec += dt;
    if (sampleSec >= SAMPLE_SEC)
    {
        sampleSec = 0.0f;
        for (int k = 0; k < GameSettings::STAT_COUNT; ++k)
            history[k][historyHead] = (float)StatValue(k);
        historyHead = (historyHead + 1) % HISTORY;
    }
}

double NetStatusHud::StatValue(int stat) const
{
    switch (stat)
    {
    case GameSettings::STAT_NETWORK_RTT:      return stats.rttMs;
    case GameSettings::STAT_RTT_JITTER:       return stats.rttJitterMs;
    case GameSettings::STAT_PACKET_LOSS:      return stats.PacketLossPct();
    case GameSettings::STAT_INCOMING_LOSS:    return stats.inLossPct;
    case GameSettings::STAT_OUTGOING_LOSS:    return stats.outLossPct;
    case GameSettings::STAT_CLIENT_FPS:       return stats.clientFps;
    case GameSettings::STAT_SERVER_TICK_RATE: return stats.serverTickRate;
    case GameSettings::STAT_ENCRYPTION:       return stats.encrypted ? 1.0 : 0.0;
    default:                                  return stats.atdDelayMs;
    }
}

int NetStatusHud::StatLevel(int stat, double v)
{
    switch (stat)
    {
    case GameSettings::STAT_NETWORK_RTT:
        return (v >= PING_CRIT_MS) ? 2 : (v >= PING_WARN_MS) ? 1 : 0;
    case GameSettings::STAT_PACKET_LOSS:
    case GameSettings::STAT_INCOMING_LOSS:
    case GameSettings::STAT_OUTGOING_LOSS:
        return (v >= LOSS_CRIT_PCT) ? 2 : (v >= LOSS_WARN_PCT) ? 1 : 0;
    case GameSettings::STAT_CLIENT_FPS:   // 0 はまだ1秒たっていない
        return (v <= 0.0) ? 0 : (v < CLIENT_FPS_CRIT) ? 2 : (v < CLIENT_FPS_WARN) ? 1 : 0;
    case GameSettings::STAT_SERVER_TICK_RATE:
        return (v <= 0.0) ? 0 : (v < SERVER_TICK_CRIT) ? 2 : (v < SERVER_TICK_WARN) ? 1 : 0;
    case GameSettings::STAT_ENCRYPTION:   // 暗号化していなければ赤い字（警告の札は出さない）
        return (v <= 0.0) ? 2 : 0;
    default:   // Network RTT Jitter と Fairness Delay は警告にしない（VALORANT にも警告は無い）
        return 0;
    }
}

float NetStatusHud::GraphMax(int stat)
{
    switch (stat)
    {
    case GameSettings::STAT_NETWORK_RTT:      return 200.0f;
    case GameSettings::STAT_RTT_JITTER:       return 50.0f;
    case GameSettings::STAT_CLIENT_FPS:       return 240.0f;
    case GameSettings::STAT_SERVER_TICK_RATE: return 70.0f;
    case GameSettings::STAT_FAIRNESS_DELAY:   return 150.0f;
    default:                                  return 20.0f;   // ロスの3つ（%）
    }
}

double NetStatusHud::WidestValue(int stat)
{
    switch (stat)
    {
    case GameSettings::STAT_PACKET_LOSS:
    case GameSettings::STAT_INCOMING_LOSS:
    case GameSettings::STAT_OUTGOING_LOSS:
        return 100.0;
    case GameSettings::STAT_ENCRYPTION:   // 方式の名前のほうが長い
        return 1.0;
    default:   // ms と FPS・tick は3桁まで
        return 999.0;
    }
}

void NetStatusHud::FormatStat(int stat, double v, char* buf, size_t size)
{
    const char* name = UiText::StatName(stat);
    switch (stat)
    {
    case GameSettings::STAT_NETWORK_RTT:
    case GameSettings::STAT_RTT_JITTER:
    case GameSettings::STAT_FAIRNESS_DELAY:
        sprintf_s(buf, size, "%s: %d ms", name, (int)(v + 0.5));
        break;
    case GameSettings::STAT_PACKET_LOSS:
    case GameSettings::STAT_INCOMING_LOSS:
    case GameSettings::STAT_OUTGOING_LOSS:
        sprintf_s(buf, size, "%s: %.1f%%", name, v);
        break;
    case GameSettings::STAT_ENCRYPTION:
        sprintf_s(buf, size, "%s: %s", name, (v > 0.0) ? "ChaCha20-Poly1305" : "Off");
        break;
    default:   // Client FPS・Server Tick Rate
        sprintf_s(buf, size, "%s: %d", name, (int)(v + 0.5));
        break;
    }
}

void NetStatusHud::DrawGraph(Graphics& g, int stat, float x, float y) const
{
    g.HudRect(x, y, GRAPH_W, GRAPH_H, UiParts::Rgba(0.12f, 0.13f, 0.16f, 0.8f));
    const float maxV = GraphMax(stat);
    for (int n = 0; n < HISTORY; ++n)
    {
        const float v = history[stat][(historyHead + n) % HISTORY];   // 左から古い順
        float h = GRAPH_H * v / maxV;
        if (h > GRAPH_H) h = GRAPH_H;
        if (h < 1.0f) continue;
        const int level = StatLevel(stat, v);
        const auto color = (level == 2) ? UiParts::Rgba(0.9f, 0.3f, 0.25f, 1.0f)
            : (level == 1) ? UiParts::Rgba(0.95f, 0.75f, 0.2f, 1.0f)
            : UiParts::Rgba(0.55f, 0.75f, 0.95f, 1.0f);
        g.HudRect(x + n * 2.0f, y + GRAPH_H - h, 2.0f, h, color);
    }
}

void NetStatusHud::Draw(Graphics& g, const unsigned char* modes) const
{
    // 443番の中継を通っている間は、数字の設定によらずいつも出す（N2b）。数字と警告はその下
    float y = TOP;
    if (RelayRoute::UseRelay(RelayRoute::Target::Game))
    {
        const float w = g.HudMeasure(UiText::RELAY_MARK, WARN_SCALE).x + 20.0f;
        g.HudRect(LEFT, y, w, WARN_H, UiParts::Rgba(0.16f, 0.42f, 0.66f, 0.9f));
        g.HudText(UiText::RELAY_MARK, LEFT + 10.0f, y - 1.0f, UiParts::Rgba(1.0f, 1.0f, 1.0f, 1.0f), WARN_SCALE);
        y += WARN_STEP;
    }
    if (!stats.valid) return;

    // 数字：キルの表示と同じ高さから、1枚の薄い下地にまとめて並べる。
    // 文字の列の幅は出す項目のいちばん長い値で決め、値が変わってもグラフが横に動かないようにする
    int   rows = 0;
    float textW = 0.0f;
    bool  anyGraph = false;
    for (int k = 0; k < GameSettings::STAT_COUNT; ++k)
    {
        if (modes[k] == GameSettings::MODE_HIDE) continue;
        ++rows;
        if (HasText(k, modes[k]))
        {
            char buf[64];
            FormatStat(k, WidestValue(k), buf, sizeof(buf));
            const float w = g.HudMeasure(buf, STAT_SCALE).x;
            if (w > textW) textW = w;
        }
        if (HasGraph(k, modes[k])) anyGraph = true;
    }

    if (rows > 0)
    {
        const float graphX = (textW > 0.0f) ? textW + STAT_GAP : 0.0f;
        const float innerW = anyGraph ? graphX + GRAPH_W : textW;
        g.HudRect(LEFT, y, innerW + STAT_PAD * 2.0f, STAT_ROW_H * rows + STAT_PAD * 2.0f,
            UiParts::Rgba(0.0f, 0.0f, 0.0f, 0.35f));

        const float x = LEFT + STAT_PAD;
        y += STAT_PAD;
        for (int k = 0; k < GameSettings::STAT_COUNT; ++k)
        {
            const int mode = modes[k];
            if (mode == GameSettings::MODE_HIDE) continue;
            const double v = StatValue(k);
            if (HasText(k, mode))
            {
                char buf[64];
                FormatStat(k, v, buf, sizeof(buf));
                const int level = StatLevel(k, v);
                const auto color = (level == 2) ? UiParts::Rgba(1.0f, 0.45f, 0.4f, 1.0f)
                    : (level == 1) ? UiParts::Rgba(1.0f, 0.8f, 0.3f, 1.0f)
                    : UiParts::Rgba(0.85f, 0.9f, 0.95f, 1.0f);
                // 字は行の下寄りに描かれるので、少し上へずらして行の真ん中に見せる
                g.HudText(buf, x, y - 3.0f, color, STAT_SCALE);
            }
            if (HasGraph(k, mode)) DrawGraph(g, k, x + graphX, y + (STAT_ROW_H - GRAPH_H) * 0.5f);
            y += STAT_ROW_H;
        }
        y += STAT_PAD + 6.0f;   // 警告との間
    }

    // 警告：数字の下（数字を出していなければキルの表示と同じ高さ）。黄は警告、赤は深刻
    static const char* const warnText[WARN_COUNT] =
    {
        UiText::WARN_HIGH_PING, UiText::WARN_NETWORK_PROBLEM,
        UiText::WARN_LOW_CLIENT_FPS, UiText::WARN_LOW_SERVER_FPS,
    };
    for (int i = 0; i < WARN_COUNT; ++i)
    {
        if (shown[i] == 0) continue;
        const float w = g.HudMeasure(warnText[i], WARN_SCALE).x + 20.0f;
        g.HudRect(LEFT, y, w, WARN_H, (shown[i] == 2) ? UiParts::Rgba(0.72f, 0.16f, 0.12f, 0.9f)
            : UiParts::Rgba(0.77f, 0.58f, 0.09f, 0.9f));
        g.HudText(warnText[i], LEFT + 10.0f, y - 1.0f, UiParts::Rgba(1.0f, 1.0f, 1.0f, 1.0f), WARN_SCALE);
        y += WARN_STEP;
    }
}