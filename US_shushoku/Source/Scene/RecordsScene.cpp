/**
 * @file RecordsScene.cpp
 * @brief RecordsScene の実装（R3a）。
 */
#include "Scene/RecordsScene.h"
#include "Network/PlayerAccount.h"
#include "Render/Graphics.h"
#include "App/Input.h"
#include "UI/UiParts.h"
#include "UI/UiText.h"
#include <algorithm>

namespace
{
    constexpr float MIN_AGE = 0.3f;          ///< 開いてすぐのクリック・キーは拾わない（UiParts::PressGate と同じ長さ）
    constexpr size_t PAGE = 20;              ///< 1回に読む試合の数（PlayerAccount::ListMatches と同じ）
    constexpr float LIST_X = 40.0f;          ///< 一覧
    constexpr float LIST_Y = 96.0f;
    constexpr float LIST_W = 560.0f;
    constexpr float ROW_H = 44.0f;
    constexpr int VISIBLE = 12;              ///< 一覧に一度に出す行
    constexpr float DETAIL_X = 630.0f;       ///< 試合の表
    constexpr float DETAIL_Y = 96.0f;
    constexpr float DETAIL_W = 610.0f;
    constexpr float DETAIL_H = 560.0f;
    constexpr float BACK_X = 1090.0f;        ///< 戻るボタン（右上。タイトルのアカウントのボタンと高さをそろえる）
    constexpr float BACK_Y = 18.0f;
    constexpr float BACK_W = 160.0f;
    constexpr float BACK_H = 44.0f;
    constexpr float REPLAY_X = DETAIL_X + 20.0f;   ///< リプレイを見るボタン（試合の表の下）
    constexpr float REPLAY_Y = DETAIL_Y + DETAIL_H - 56.0f;
    constexpr float REPLAY_W = 230.0f;
    constexpr float REPLAY_H = 40.0f;

    bool Hit(float x, float y, float w, float h, float mx, float my)
    {
        return mx >= x && mx <= x + w && my >= y && my <= y + h;
    }

    /// @brief 結果の色（勝ちは金、負けは赤、ほかは灰色）
    DirectX::XMVECTORF32 ResultColor(const std::string& result)
    {
        using UiParts::Rgba;
        if (result == "win") return Rgba(1.0f, 0.85f, 0.4f, 1.0f);
        if (result == "lose") return Rgba(0.9f, 0.45f, 0.42f, 1.0f);
        return Rgba(0.7f, 0.72f, 0.78f, 1.0f);
    }

    /// @brief 数（-1 は「-」）
    std::string NumText(int v)
    {
        return v < 0 ? std::string("-") : std::to_string(v);
    }

    const char* OutcomeText(const std::string& o)
    {
        if (o == "left") return UiText::REC_OUT_LEFT;
        if (o == "dropped") return UiText::REC_OUT_DROPPED;
        if (o == "out") return UiText::REC_OUT_OUT;
        if (o == "kicked") return UiText::REC_OUT_KICKED;
        return "";
    }
}

RecordsScene::RecordsScene(Graphics&)
{
    if (PlayerAccount::Get().LoggedIn()) RequestList();
    else error = UiText::REC_NEED_LOGIN;
}

void RecordsScene::RequestList()
{
    if (listTicket != 0) return;
    listTicket = PlayerAccount::Get().ListMatches(items.empty() ? 0 : items.back().id);
}

void RecordsScene::Select(int index)
{
    if (index < 0 || index >= (int)items.size()) return;
    selected = index;
    replayError.clear();
    if (selected < scroll) scroll = selected;
    if (selected >= scroll + VISIBLE) scroll = selected - VISIBLE + 1;
    RequestDetailIfNeeded();
}

void RecordsScene::RequestDetailIfNeeded()
{
    if (detailTicket != 0 || selected < 0 || selected >= (int)items.size()) return;
    const int64_t id = items[selected].id;
    if (details.find(id) == details.end()) detailTicket = PlayerAccount::Get().LoadMatch(id);
}

void RecordsScene::Resume()
{
    finished = false;
    next = SceneType::Title;
    age = 0.0f;
    prevUp = prevDown = prevClick = true;   // 再生の画面で押していたキーを拾わない
}

void RecordsScene::OpenReplay()
{
    if (replayTicket != 0 || selected < 0 || selected >= (int)items.size()) return;
    const auto found = details.find(items[selected].id);
    if (found == details.end() || !found->second.replay) return;
    replayError.clear();
    // 前に落としたものがあれば、それを読む（2回目からは落とさない）
    ReplayData::Match m;
    if (ReplayData::Load(found->first, m))
    {
        PlayReplay(std::move(m), found->second);
        return;
    }
    replayId = found->first;
    replayTicket = PlayerAccount::Get().DownloadReplay(replayId);
}

void RecordsScene::PlayReplay(ReplayData::Match&& m, const MatchRecords::Detail& d)
{
    replay = std::move(m);
    replayDetail = d;
    next = SceneType::Replay;
    finished = true;
}

void RecordsScene::Update(float dt, Graphics&)
{
    age += dt;
    PlayerAccount& acc = PlayerAccount::Get();

    // 届いた一覧と表
    PlayerAccount::Result res;
    if (listTicket != 0 && acc.TakeResult(listTicket, res))
    {
        listTicket = 0;
        std::vector<MatchRecords::Item> page;
        if (res.ok && MatchRecords::ParseList(res.body, page))
        {
            hasMore = page.size() >= PAGE;
            items.insert(items.end(), page.begin(), page.end());
            listLoaded = true;
            error.clear();
            if (selected < 0) Select(0);
        }
        else error = res.message.empty() ? std::string(UiText::REC_ERROR) : res.message;
    }
    if (detailTicket != 0 && acc.TakeResult(detailTicket, res))
    {
        detailTicket = 0;
        MatchRecords::Detail d;
        if (res.ok && MatchRecords::ParseDetail(res.body, d)) details[d.id] = d;
        else error = res.message.empty() ? std::string(UiText::REC_ERROR) : res.message;
        RequestDetailIfNeeded();   // 待っている間に選び直していたら、その試合の表を頼む
    }
    if (replayTicket != 0 && acc.TakeResult(replayTicket, res))
    {
        // 落としたリプレイは、形を確かめてから置き、そのまま再生の画面へ
        replayTicket = 0;
        ReplayData::Match m;
        const auto found = details.find(replayId);
        if (!res.ok) replayError = res.message.empty() ? std::string(UiText::REP_BROKEN) : res.message;
        else if (found == details.end() || !ReplayData::Save(replayId, res.body, m)) replayError = UiText::REP_BROKEN;
        else
        {
            PlayReplay(std::move(m), found->second);
            return;
        }
    }
    if (!acc.LoggedIn() && error.empty()) error = UiText::REC_NEED_LOGIN;   // ログインが切れた

    // ほかの窓で押したキーとクリックは拾わない（Input::KeyDown はほかの窓の分も拾う）
    const bool front = (GetForegroundWindow() == Input::GetWindow());
    const bool up = front && Input::KeyDown(VK_UP);
    const bool down = front && Input::KeyDown(VK_DOWN);
    const bool click = front && Input::KeyDown(VK_LBUTTON);
    const bool upPressed = up && !prevUp, downPressed = down && !prevDown, clicked = click && !prevClick;
    prevUp = up;
    prevDown = down;
    prevClick = click;
    if (!front || age < MIN_AGE) return;

    for (const Input::TextEvent& e : Input::TextEvents())
    {
        if (e.ch == 0x1B) { finished = true; return; }    // Esc
        if (e.ch == 0x0D && hasMore) RequestList();      // Enter：もっと見る
        if (e.ch == L'r' || e.ch == L'R') OpenReplay();  // R：リプレイ
    }
    if (upPressed) Select((std::max)(0, selected - 1));
    if (downPressed) Select(selected + 1);

    float mx = 0.0f, my = 0.0f;
    if (clicked && UiParts::CursorToHud(mx, my))
    {
        if (Hit(BACK_X, BACK_Y, BACK_W, BACK_H, mx, my)) { finished = true; return; }
        if (Hit(REPLAY_X, REPLAY_Y, REPLAY_W, REPLAY_H, mx, my)) OpenReplay();
        if (Hit(LIST_X, LIST_Y, LIST_W, ROW_H * (VISIBLE + 1), mx, my))
        {
            const int row = scroll + (int)((my - LIST_Y) / ROW_H);
            if (row < (int)items.size()) Select(row);
            else if (row == (int)items.size() && hasMore) RequestList();
        }
    }
}

void RecordsScene::Draw(Graphics& g)
{
    using namespace UiParts;
    const auto WHITE = Rgba(1.0f, 1.0f, 1.0f, 1.0f);
    const auto GRAY = Rgba(0.6f, 0.65f, 0.75f, 1.0f);
    float mx = -1.0f, my = -1.0f;
    if (GetForegroundWindow() != Input::GetWindow() || !CursorToHud(mx, my)) mx = my = -1.0f;
    g.BeginHUD();

    // 見出しと、ログインしている人の名前
    g.HudText(UiText::REC_TITLE, LIST_X, 22.0f, WHITE, 1.0f);
    const PlayerAccount& acc = PlayerAccount::Get();
    if (acc.LoggedIn())
        g.HudText(acc.DisplayName(), LIST_X + g.HudMeasure(UiText::REC_TITLE, 1.0f).x + 24.0f, 40.0f, GRAY, 0.55f);

    // 戻る（右上）
    const bool backHot = Hit(BACK_X, BACK_Y, BACK_W, BACK_H, mx, my);
    g.HudRect(BACK_X, BACK_Y, BACK_W, BACK_H, Rgba(0.0f, 0.0f, 0.0f, backHot ? 0.8f : 0.45f));
    const std::string back = std::string("Esc  ") + UiText::REC_BACK;
    g.HudText(back, BACK_X + (BACK_W - g.HudMeasure(back, 0.6f).x) * 0.5f, BACK_Y + 4.0f,
        backHot ? Rgba(1.0f, 0.85f, 0.4f, 1.0f) : Rgba(0.8f, 0.82f, 0.88f, 1.0f), 0.6f);

    DrawList(g, mx, my);
    DrawDetail(g, mx, my);

    CenterText(g, UiText::REC_KEYS, 680.0f, GRAY, 0.45f);
    g.EndHUD();
}

void RecordsScene::DrawList(Graphics& g, float mx, float my) const
{
    using namespace UiParts;
    const auto WHITE = Rgba(1.0f, 1.0f, 1.0f, 1.0f);
    const auto GRAY = Rgba(0.6f, 0.65f, 0.75f, 1.0f);
    if (!listLoaded)
    {
        g.HudText(error.empty() ? UiText::REC_LOADING : error, LIST_X + 12.0f, LIST_Y + 8.0f, GRAY, 0.55f);
        return;
    }
    if (items.empty())
    {
        g.HudText(error.empty() ? UiText::REC_EMPTY : error, LIST_X + 12.0f, LIST_Y + 8.0f, GRAY, 0.5f);
        return;
    }
    const int last = (std::min)((int)items.size(), scroll + VISIBLE);
    for (int i = scroll; i < last; ++i)
    {
        const MatchRecords::Item& it = items[i];
        const float y = LIST_Y + (i - scroll) * ROW_H;
        const bool hot = Hit(LIST_X, y, LIST_W, ROW_H, mx, my);
        if (i == selected) g.HudRect(LIST_X, y, LIST_W, ROW_H - 4.0f, Rgba(0.95f, 0.78f, 0.3f, 0.22f));
        else g.HudRect(LIST_X, y, LIST_W, ROW_H - 4.0f, Rgba(0.0f, 0.0f, 0.0f, hot ? 0.55f : 0.35f));
        const float ty = y + 7.0f;
        g.HudText(MatchRecords::DateText(it.endedAt), LIST_X + 12.0f, ty, GRAY, 0.5f);
        g.HudText(MatchRecords::ModeLabel(it.mode), LIST_X + 140.0f, ty, WHITE, 0.5f);
        g.HudText(MatchRecords::ResultLabel(it.result), LIST_X + 228.0f, ty, ResultColor(it.result), 0.5f);
        g.HudText(MatchRecords::ScoreText(it.teamRounds, it.team), LIST_X + 330.0f, ty, WHITE, 0.5f);
        if (it.kills >= 0) g.HudText(NumText(it.kills) + " / " + NumText(it.deaths), LIST_X + 410.0f, ty, WHITE, 0.5f);
        if (it.replay) g.HudText(UiText::REC_REPLAY_MARK, LIST_X + 478.0f, ty + 3.0f, Rgba(0.55f, 0.8f, 1.0f, 1.0f), 0.42f);
    }
    // 続きがあれば、最後の行の下に「もっと見る」（読んでいる間は「読み込んでいます」）
    if (hasMore && last == (int)items.size())
    {
        const float y = LIST_Y + (last - scroll) * ROW_H;
        if (y + ROW_H <= LIST_Y + ROW_H * (VISIBLE + 1))
        {
            const bool hot = Hit(LIST_X, y, LIST_W, ROW_H, mx, my);
            g.HudRect(LIST_X, y, LIST_W, ROW_H - 4.0f, Rgba(0.0f, 0.0f, 0.0f, hot ? 0.55f : 0.35f));
            const char* label = listTicket != 0 ? UiText::REC_LOADING : UiText::REC_MORE;
            g.HudText(label, LIST_X + (LIST_W - g.HudMeasure(label, 0.5f).x) * 0.5f, y + 7.0f,
                hot ? Rgba(1.0f, 0.85f, 0.4f, 1.0f) : GRAY, 0.5f);
        }
    }
}

void RecordsScene::DrawDetail(Graphics& g, float mx, float my) const
{
    using namespace UiParts;
    const auto WHITE = Rgba(1.0f, 1.0f, 1.0f, 1.0f);
    const auto GRAY = Rgba(0.6f, 0.65f, 0.75f, 1.0f);
    g.HudRect(DETAIL_X, DETAIL_Y, DETAIL_W, DETAIL_H, Rgba(0.0f, 0.0f, 0.0f, 0.35f));
    const float x = DETAIL_X + 20.0f;
    if (selected < 0 || selected >= (int)items.size())
    {
        if (listLoaded && !items.empty()) g.HudText(UiText::REC_PICK, x, DETAIL_Y + 20.0f, GRAY, 0.5f);
        return;
    }
    const auto found = details.find(items[selected].id);
    if (found == details.end())
    {
        g.HudText(detailTicket != 0 ? UiText::REC_LOADING : error, x, DETAIL_Y + 20.0f, GRAY, 0.5f);
        return;
    }
    const MatchRecords::Detail& d = found->second;

    // 見出し：モード・マップ・日時と長さ、結果と得点
    int myTeam = 0;
    for (const MatchRecords::Seat& s : d.seats) if (s.me) myTeam = s.team;
    g.HudText(std::string(MatchRecords::ModeLabel(d.mode)) + "    " + d.map, x, DETAIL_Y + 14.0f, WHITE, 0.6f);
    g.HudText(MatchRecords::DateText(d.endedAt) + "    " + MatchRecords::LengthText(d.startedAt, d.endedAt),
        x, DETAIL_Y + 50.0f, GRAY, 0.5f);
    const char* result = MatchRecords::ResultLabel(d.result);
    g.HudText(result, x, DETAIL_Y + 84.0f, ResultColor(d.result), 1.0f);
    g.HudText(MatchRecords::ScoreText(d.teamRounds, myTeam), x + g.HudMeasure(result, 1.0f).x + 24.0f, DETAIL_Y + 94.0f, WHITE, 0.8f);

    // 全員の表
    const float cols[7] = { x + 14.0f, x + 214.0f, x + 262.0f, x + 310.0f, x + 392.0f, x + 474.0f, x + 520.0f };
    const char* heads[7] = { UiText::REC_COL_NAME, UiText::REC_COL_KILLS, UiText::REC_COL_DEATHS, UiText::REC_COL_DAMAGE,
        UiText::REC_COL_ASSISTS, UiText::REC_COL_FIRST, UiText::REC_COL_ACCURACY };
    const float headY = DETAIL_Y + 158.0f;
    for (int c = 0; c < 7; ++c) g.HudText(heads[c], cols[c], headY, GRAY, 0.42f);
    float y = headY + 32.0f;
    for (const MatchRecords::Seat& s : d.seats)
    {
        // 味方（自分のチーム）は青、敵は赤の印。4人戦は自分だけが青
        const bool ally = (d.mode == "ffa4") ? s.me : (s.team == myTeam);
        if (s.me) g.HudRect(x, y - 4.0f, DETAIL_W - 40.0f, 44.0f, Rgba(1.0f, 1.0f, 1.0f, 0.07f));
        g.HudRect(x, y - 4.0f, 5.0f, 44.0f, ally ? Rgba(0.35f, 0.6f, 1.0f, 1.0f) : Rgba(1.0f, 0.4f, 0.35f, 1.0f));
        std::string name = s.bot ? UiText::REC_BOT : s.guest ? UiText::REC_GUEST : s.name;
        if (s.me) name += UiText::REC_ME;
        g.HudText(name, cols[0], y, WHITE, 0.5f);
        const char* outcome = OutcomeText(s.outcome);
        if (*outcome) g.HudText(outcome, cols[0], y + 22.0f, GRAY, 0.38f);
        g.HudText(std::to_string(s.kills), cols[1], y, WHITE, 0.5f);
        g.HudText(std::to_string(s.deaths), cols[2], y, WHITE, 0.5f);
        g.HudText(NumText(s.damage), cols[3], y, WHITE, 0.5f);
        g.HudText(NumText(s.assists), cols[4], y, WHITE, 0.5f);
        g.HudText(NumText(s.firstKills), cols[5], y, WHITE, 0.5f);
        const std::string acc = (s.fired > 0 && s.hits >= 0) ? std::to_string(s.hits * 100 / s.fired) + "%" : std::string("-");
        g.HudText(acc, cols[6], y, WHITE, 0.5f);
        y += 52.0f;
    }

    // リプレイ：見るボタン（R キーでも）。右に大きさ、落としている間と開けなかったときはその知らせ
    if (!d.replay)
    {
        g.HudText(UiText::REC_REPLAY_NO, x, DETAIL_Y + DETAIL_H - 44.0f, GRAY, 0.45f);
        return;
    }
    const bool hot = (replayTicket == 0) && Hit(REPLAY_X, REPLAY_Y, REPLAY_W, REPLAY_H, mx, my);
    g.HudRect(REPLAY_X, REPLAY_Y, REPLAY_W, REPLAY_H, hot ? Rgba(0.2f, 0.45f, 0.75f, 0.95f) : Rgba(0.12f, 0.3f, 0.55f, 0.85f));
    g.HudText(UiText::REC_REPLAY_WATCH, REPLAY_X + (REPLAY_W - g.HudMeasure(UiText::REC_REPLAY_WATCH, 0.5f).x) * 0.5f,
        REPLAY_Y + 6.0f, WHITE, 0.5f);
    const std::string note = (replayTicket != 0) ? std::string(UiText::REC_REPLAY_DOWNLOADING)
        : !replayError.empty() ? replayError : UiText::RecKb(d.replayBytes);
    float ns = 0.42f;   // 長い知らせは、パネルに収まるまで小さくする
    const float nw = g.HudMeasure(note, ns).x;
    if (nw > 320.0f) ns *= 320.0f / nw;
    g.HudText(note, REPLAY_X + REPLAY_W + 16.0f, REPLAY_Y + 10.0f, replayError.empty() ? GRAY : Rgba(1.0f, 0.55f, 0.5f, 1.0f), ns);
}