/**
 * @file DiagScene.cpp
 * @brief DiagScene：接続診断の結果を並べる。
 */
#include "Scene/DiagScene.h"
#include "Render/Graphics.h"
#include "App/Input.h"
#include "Net/Packets.h"   // PROTOCOL_VERSION
#include "UI/UiText.h"
#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
    using State = ConnectionDiag::State;
    using Probe = ConnectionDiag::Probe;
    using Report = ConnectionDiag::Report;

    // 配置（HUD の 1280x720 座標）
    constexpr float PANEL_X = 140.0f;
    constexpr float PANEL_W = 1000.0f;
    constexpr float ROW_TOP = 136.0f;
    constexpr float ROW_H = 32.0f;
    constexpr float LABEL_X = 170.0f;
    constexpr float VALUE_X = 590.0f;
    constexpr float ROW_SCALE = 0.55f;
    constexpr float RESULT_Y = 406.0f;   ///< 結果（中継の行を足して、行の下へ 32 下げた。N2b）
    constexpr float CAUSE_Y = 464.0f;    ///< 理由の1行目

    const auto WHITE = UiParts::Rgba(1.0f, 1.0f, 1.0f, 1.0f);
    const auto GRAY = UiParts::Rgba(0.6f, 0.65f, 0.75f, 1.0f);
    const auto GOOD = UiParts::Rgba(0.55f, 1.0f, 0.65f, 1.0f);
    const auto WARN = UiParts::Rgba(1.0f, 0.55f, 0.35f, 1.0f);

    /// @brief 住所を文字にする。外向き（公開）の IP は最後の数字を伏せる。手元の家庭内の IP はそのまま
    std::string AddressText(const DiagEndpoint& e)
    {
        const uint8_t* b = (const uint8_t*)&e.host;
        const bool local = b[0] == 10 || b[0] == 127 || (b[0] == 172 && (b[1] & 0xF0) == 16)
            || (b[0] == 192 && b[1] == 168) || (b[0] == 169 && b[1] == 254) || (b[0] == 100 && (b[1] & 0xC0) == 64);
        char buf[48];
        if (local) std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u:%u", b[0], b[1], b[2], b[3], e.port);
        else       std::snprintf(buf, sizeof(buf), "%u.%u.%u.*:%u", b[0], b[1], b[2], e.port);
        return buf;
    }

    /// @brief 調べている途中の「調べています...」。点の数で動いているのが分かるようにする
    std::string Running(float time)
    {
        return std::string(UiText::DIAG_RUNNING) + std::string((int)(time * 2.0f) % 4, '.');
    }

    /// @brief 1行の値と色
    struct Cell
    {
        std::string text;
        DirectX::XMVECTORF32 color;
    };

    /// @brief ロビー・ゲームサーバーの行
    Cell ServerCell(const Probe& p, float time, bool showPort)
    {
        switch (p.state)
        {
        case State::Ok:
            return { showPort ? UiText::DiagReachedFrom(p.serverPort, p.rttMs, p.attempt) : UiText::DiagReached(p.rttMs, p.attempt), GOOD };
        case State::Failed:  return { UiText::DIAG_NO_REPLY, WARN };
        case State::Running: return { Running(time), GRAY };
        default:             return { UiText::DIAG_SKIPPED, GRAY };
        }
    }

    /// @brief STUN の行（見えた外向きの住所と往復の時間）
    Cell StunCell(const Probe& p, float time)
    {
        switch (p.state)
        {
        case State::Ok:      return { AddressText(p.seen) + "   " + std::to_string(p.rttMs) + "ms", GOOD };
        case State::Failed:  return { UiText::DIAG_NO_REPLY, WARN };
        case State::Running: return { Running(time), GRAY };
        default:             return { UiText::DIAG_SKIPPED, GRAY };
        }
    }

    Cell ProxyCell(const Report& r, float time)
    {
        if (r.proxyState == State::Running) return { Running(time), GRAY };
        if (r.proxyState != State::Ok) return { r.proxyState == State::Failed ? UiText::DIAG_PROXY_UNKNOWN : UiText::DIAG_SKIPPED, GRAY };
        std::string server = r.proxyServer.substr(0, 40);   // 長い指定（http=…;https=…）は切る
        switch (r.proxy)
        {
        case ConnectionDiag::Proxy::Manual: return { UiText::DIAG_PROXY_MANUAL + server, WARN };
        case ConnectionDiag::Proxy::Auto:   return { UiText::DIAG_PROXY_AUTO + server, WARN };
        default:                            return { UiText::DIAG_PROXY_NONE, WHITE };
        }
    }

    /// @brief 443番の中継の行（N2b）。開けなかった理由は長いので、行には短く出し、理由の欄に全文を出す
    Cell RelayCell(const Report& r, float time)
    {
        using Path = ConnectionDiag::RelayPath;
        switch (r.relay.state)
        {
        case State::Ok:
        {
            const char* how = (r.relayPath == Path::Direct) ? UiText::RELAY_PATH_DIRECT
                : (r.relayPath == Path::NamedProxy) ? UiText::RELAY_PATH_PROXY : UiText::RELAY_PATH_SETTINGS;
            return { UiText::DiagRelayReached(r.relay.rttMs, how), GOOD };
        }
        case State::Failed:
            return { r.relayPath != Path::None ? UiText::DIAG_RELAY_NO_REPLY : UiText::DIAG_RELAY_FAILED, WARN };
        case State::Running: return { Running(time), GRAY };
        default:             return { UiText::DIAG_SKIPPED, GRAY };
        }
    }

    /// @brief 遊べるか。ロビーとゲームサーバーの両方に届き、版が合っていること
    bool Playable(const Report& r)
    {
        return r.lobby.state == State::Ok && r.game.state == State::Ok
            && r.lobby.serverVersion == PROTOCOL_VERSION && r.game.serverVersion == PROTOCOL_VERSION;
    }

    /// @brief 443番の中継で遊べるか（中継を通してロビーに届き、版が合っていること。N2b）
    bool RelayPlayable(const Report& r)
    {
        return r.relay.state == State::Ok && r.relay.serverVersion == PROTOCOL_VERSION;
    }

    /// @brief 長い文は、画面の幅に収まるよう小さくして真ん中に出す
    void FitCenterText(Graphics& g, const std::string& text, float y, DirectX::XMVECTORF32 color, float scale)
    {
        const float maxW = UiParts::SCREEN_W - 80.0f;
        const float w = g.HudMeasure(text, scale).x;
        if (w > maxW) scale *= maxW / w;
        UiParts::CenterText(g, text, y, color, scale);
    }

    /// @brief つながらない理由と、気をつけること
    std::vector<std::string> Causes(const Report& r)
    {
        std::vector<std::string> out;
        if (r.resolveFailed) { out.push_back(UiText::DIAG_CAUSE_NAME); return out; }
        const bool lobbyOk = r.lobby.state == State::Ok;
        const bool gameOk = r.game.state == State::Ok;
        if (lobbyOk && !gameOk)       out.push_back(UiText::DIAG_CAUSE_GAME);
        else if (!lobbyOk && gameOk)  out.push_back(UiText::DIAG_CAUSE_LOBBY);
        else if (!lobbyOk && !gameOk) out.push_back(r.stunA.state == State::Ok ? UiText::DIAG_CAUSE_PORTS : UiText::DIAG_CAUSE_NONE);
        const uint16_t serverVer = lobbyOk ? r.lobby.serverVersion : gameOk ? r.game.serverVersion : PROTOCOL_VERSION;
        if (serverVer != PROTOCOL_VERSION) out.push_back(UiText::DiagVersionMismatch(serverVer, PROTOCOL_VERSION));
        const bool proxied = r.proxy == ConnectionDiag::Proxy::Manual || r.proxy == ConnectionDiag::Proxy::Auto;
        if (proxied && !(lobbyOk && gameOk)) out.push_back(UiText::DIAG_CAUSE_PROXY);
        // 443番の中継（N2b）。UDP がだめでも中継で遊べるなら、そう伝える。中継も開けなければ、その理由
        if (!Playable(r) && RelayPlayable(r)) out.push_back(UiText::DIAG_CAUSE_RELAY);
        if (r.relay.state == State::Failed && r.relayPath == ConnectionDiag::RelayPath::None)
            out.push_back(r.relayError.empty() ? std::string(UiText::DIAG_RELAY_TIMEOUT) : r.relayError);
        return out;
    }

    /// @brief NAT について、観測から言えること
    std::vector<const char*> NatLines(const Report& r)
    {
        DiagNatInput in;
        in.local = r.local;
        in.stunA = r.stunA.seen;
        in.stunB = r.stunB.seen;
        in.stunLater = r.stunLater.seen;
        in.lobby = r.lobby.seen;
        in.game = r.game.seen;
        const DiagNatFindings f = ClassifyNat(in);
        std::vector<const char*> out;
        if (!f.known) return out;
        if (!f.behindNat) { out.push_back(UiText::DIAG_NAT_NONE); return out; }
        out.push_back(UiText::DIAG_NAT_BEHIND);
        if (f.portPreserved) out.push_back(UiText::DIAG_NAT_PORT_KEPT);
        if (f.portByDestination) out.push_back(UiText::DIAG_NAT_BY_DEST);
        else if (f.comparedDestinations)
        {
            out.push_back(UiText::DIAG_NAT_SAME_DEST);
            out.push_back(UiText::DIAG_NAT_SAME_DEST_NOTE);
        }
        if (f.changedOverTime) out.push_back(UiText::DIAG_NAT_OVER_TIME);
        return out;
    }
}

DiagScene::DiagScene(Graphics& graphics, const std::string& ip, bool isAutomatic)
    : serverIp(ip)
    , automatic(isAutomatic)
{
}

void DiagScene::Update(float dt, Graphics& g)
{
    if (!started)
    {
        diag.Start(serverIp);
        started = true;
    }
    time += dt;
    report = diag.Snapshot();

    // ESC はいつでも、クリックと Enter は前の画面のキーを離してから。どちらもタイトルへ戻る
    // （調べている途中なら、スレッドには止めるよう伝えて待たずに戻る）
    const bool front = (GetForegroundWindow() == Input::GetWindow());
    if ((front && Input::KeyDown(VK_ESCAPE)) || gate.Update(dt, UiParts::ConfirmHeld()))
    {
        finished = true;
        return;
    }
    if (automatic && report.done)
    {
        remain -= dt;
        if (remain <= 0.0f) finished = true;
    }
}

void DiagScene::Draw(Graphics& g)
{
    using namespace UiParts;
    g.BeginHUD();

    CenterText(g, UiText::DIAG_TITLE, 18.0f, WHITE, 1.05f);
    if (automatic) CenterText(g, UiText::DIAG_AUTO, 86.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 0.55f);

    // 調べた項目
    const Cell rows[] =
    {
        ServerCell(report.lobby, time, false),
        ServerCell(report.game, time, true),
        StunCell(report.stunA, time),
        StunCell(report.stunB, time),
        StunCell(report.stunLater, time),
        { report.local.valid ? AddressText(report.local) : UiText::DIAG_SKIPPED, WHITE },
        ProxyCell(report, time),
        RelayCell(report, time),
    };
    static const char* const labels[] =
    {
        UiText::DIAG_LOBBY, UiText::DIAG_GAME, UiText::DIAG_STUN_A, UiText::DIAG_STUN_B,
        UiText::DIAG_STUN_LATER, UiText::DIAG_LOCAL, UiText::DIAG_PROXY, UiText::DIAG_RELAY,
    };
    const int count = (int)(sizeof(labels) / sizeof(labels[0]));
    g.HudRect(PANEL_X, ROW_TOP - 10.0f, PANEL_W, ROW_H * count + 16.0f, Rgba(0.0f, 0.0f, 0.0f, 0.45f));
    for (int i = 0; i < count; ++i)
    {
        const float y = ROW_TOP + ROW_H * i;
        g.HudText(labels[i], LABEL_X, y, GRAY, ROW_SCALE);
        g.HudText(rows[i].text, VALUE_X, y, rows[i].color, ROW_SCALE);
    }

    // 結果と、つながらない理由
    if (!report.done)
    {
        CenterText(g, Running(time), RESULT_Y, WHITE, 0.95f);
    }
    else
    {
        // UDP で遊べなくても、443番の中継で遊べれば「中継で遊べます」（N2b）
        const bool ok = Playable(report);
        const bool relayOk = RelayPlayable(report);
        CenterText(g, ok ? UiText::DIAG_OK : relayOk ? UiText::DIAG_OK_RELAY : UiText::DIAG_NG, RESULT_Y,
            (ok || relayOk) ? GOOD : WARN, 0.95f);
        float y = CAUSE_Y;
        for (const std::string& line : Causes(report))
        {
            FitCenterText(g, line, y, WHITE, 0.55f);
            y += 28.0f;
        }
        y += 12.0f;   // NAT のことは、理由の下に少しあけて続ける
        for (const char* line : NatLines(report))
        {
            CenterText(g, line, y, GRAY, 0.48f);
            y += 27.0f;
        }
        CenterText(g, UiText::DIAG_NOTE, 640.0f, GRAY, 0.45f);
    }

    // 戻り方
    if (!report.done)
        CenterText(g, UiText::SEARCH_CANCEL, 676.0f, GRAY, 0.55f);
    else if (automatic)
        CenterText(g, UiText::BackToTitleIn((int)std::ceil(remain)), 676.0f, GRAY, 0.55f);
    else
        CenterText(g, UiText::RESULT_CONFIRM, 676.0f, GRAY, 0.55f);

    g.EndHUD();
}