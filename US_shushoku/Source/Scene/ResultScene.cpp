#include "Scene/ResultScene.h"
#include "App/Input.h"
#include "App/Debug.h"
#include"UI/UiText.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace
{
    /// 画面に出す見出し。enum の名前（Clear / Gameover）は昔の一人用の名残なので、表示だけ対戦向けにする。
   /// Disconnect は「自分がサーバーに繋ぎ直せなかった」ときだけ来る。相手が戻らなかったときは
   /// サーバーが GameEnd を送るので VICTORY になる
    const char* Headline(ResultType t)
    {
        switch (t)
        {
        case ResultType::Clear:      return UiText::RESULT_VICTORY;
        case ResultType::Gameover:   return UiText::RESULT_DEFEAT;
        case ResultType::Disconnect: return UiText::RESULT_CONNECTION_LOST;
        case ResultType::Draw:       return UiText::RESULT_DRAW;
        case ResultType::Cancelled:  return UiText::RESULT_CANCELLED;
        case ResultType::Kicked:     return UiText::RESULT_KICKED;
        case ResultType::Left:       return UiText::RESULT_LEFT;
        case ResultType::Void:       return UiText::RESULT_VOID;
        }
        return "";
    }

    /// ログに残す名前。画面の見出しは日本語になったので、後から検索できるよう英語で別に持つ
    const char* LogName(ResultType t)
    {
        switch (t)
        {
        case ResultType::Clear:      return "VICTORY";
        case ResultType::Gameover:   return "DEFEAT";
        case ResultType::Disconnect: return "CONNECTION_LOST";
        case ResultType::Draw:       return "DRAW";
        case ResultType::Cancelled:  return "CANCELLED";
        case ResultType::Kicked:     return "KICKED";
        case ResultType::Left:       return "LEFT";
        case ResultType::Void:       return "VOID";
        }
        return "UNKNOWN";
    }

    DirectX::XMVECTORF32 HeadlineColor(ResultType t)
    {
        using UiParts::Rgba;
        switch (t)
        {
        case ResultType::Clear:      return Rgba(1.0f, 0.85f, 0.4f, 1.0f);
        case ResultType::Gameover:   return Rgba(1.0f, 0.35f, 0.3f, 1.0f);
        case ResultType::Disconnect: return Rgba(1.0f, 0.6f, 0.3f, 1.0f);
        case ResultType::Kicked:     return Rgba(1.0f, 0.35f, 0.3f, 1.0f);
        default:                     return Rgba(0.8f, 0.82f, 0.88f, 1.0f);
        }
    }

    /// 「接続が切れました」「試合中止」の理由の1行（A2）。理由が無ければ nullptr
    const char* ReasonText(ResultReason r)
    {
        switch (r)
        {
        case ResultReason::GaveUp:     return UiText::REASON_GAVE_UP;
        case ResultReason::MatchOver:  return UiText::REASON_MATCH_OVER;
        case ResultReason::NoOpponent: return UiText::REASON_NO_OPPONENT;
        case ResultReason::NoStart:    return UiText::REASON_NO_START;
        case ResultReason::NoSession:  return UiText::REASON_NO_SESSION;
        case ResultReason::Version:    return UiText::REASON_VERSION;
        default:                       return nullptr;
        }
    }

    /// 4人戦の順位表（step4c）。取ったラウンドの多い順に並べ、同点は同じ順位にする。自分の行は金
    void DrawRanking(Graphics& g, const MatchSummary& s)
    {
        using namespace UiParts;
        const int n = RuleOf(s.mode).players;
        auto rounds = [&](int slot) { return (int)s.teamRounds[TeamOf(s.mode, (uint8_t)slot)]; };
        int order[MAX_PLAYERS] = { 0, 1, 2, 3 };
        std::stable_sort(order, order + n, [&](int a, int b) { return rounds(a) > rounds(b); });

        for (int i = 0; i < n; ++i)
        {
            const int slot = order[i];
            const int r = rounds(slot);
            int rank = 1;   // 自分より多く取った人の数 + 1。同点なら同じ順位になる
            for (int k = 0; k < n; ++k)
                if (rounds(k) > r) ++rank;

            const bool me = (slot == s.mySlot);
            const float y = 330.0f + i * 44.0f;   // 見出し（y=200、大きさ 2.4）の下から
            // 自分の行の帯。乗算済みアルファなので、色（0.88, 0.69, 0.19）にも 0.35 を掛けてある
            if (me) g.HudRect(440.0f, y + 4.0f, 400.0f, 42.0f, Rgba(0.31f, 0.24f, 0.07f, 0.35f));
            const auto c = me ? Rgba(1.0f, 0.85f, 0.4f, 1.0f) : Rgba(1.0f, 1.0f, 1.0f, 1.0f);
            g.HudText(UiText::Rank(rank), 470.0f, y, c, 0.8f);
            // 呼び方は GameScene が埋めた名前（B2c）。長い名前は数字に重ならないよう小さくする
            const std::string& name = s.names[slot];
            float ns = 0.8f;
            const float nw = g.HudMeasure(name, ns).x;
            if (nw > 190.0f) ns *= 190.0f / nw;
            g.HudText(name, 580.0f, y, c, ns);
            const std::string num = std::to_string(r);
            g.HudText(num, 810.0f - g.HudMeasure(num, 0.8f).x, y, c, 0.8f);
        }
    }
}

ResultScene::ResultScene(Graphics& graphics, const MatchSummary& result)
    : summary(result)
{
    // 展示中に何が起きたかを後から追えるよう、結果をコンソールにも残す
    Debug::Log(std::string("[Result] ") + LogName(summary.type) + " "
        + std::to_string(summary.myRounds) + "-" + std::to_string(summary.oppRounds)
        + " reason=" + std::to_string((int)summary.reason));   // 理由の番号は ResultReason の並び（A2）
}

void ResultScene::Update(float dt, Graphics& g)
{
    remain -= dt;
    // 押せばすぐ、押さなくても AUTO_RETURN 秒でタイトルへ。
    // 来場者が途中で離れても、次の人は必ずタイトルから始まる
    if (gate.Update(dt, UiParts::ConfirmHeld()) || remain <= 0.0f)
        finished = true;
}

void ResultScene::Draw(Graphics& g)
{
    using namespace UiParts;
    g.BeginHUD();

    CenterText(g, Headline(summary.type), 200.0f, HeadlineColor(summary.type), 2.4f);

    // 外されたときは、スコアの代わりに理由を出す（版6）
    if (summary.type == ResultType::Kicked)
    {
        CenterText(g, UiText::RESULT_KICKED_REASON, 330.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.8f);
    }
    // 自分で抜けたときも、スコアの代わりに戻れないことを出す（版7）
    else if (summary.type == ResultType::Left)
    {
        CenterText(g, UiText::RESULT_LEFT_REASON, 330.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.8f);
    }
    // 誰かのありえない入力で試合ごと終わったときも、スコアの代わりに理由を出す（B2d-1）
    else if (summary.type == ResultType::Void)
    {
        CenterText(g, UiText::RESULT_VOID_REASON, 330.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.8f);
    }
    // 試合が始まらなかったときはスコアが無いので出さない
    else if (summary.type != ResultType::Cancelled)
    {
        if (summary.mode == GameMode::FreeForAll)
        {
            DrawRanking(g, summary);   // 4人戦は「自分 - 相手」では表せないので順位表
        }
        else
        {
            std::string score = std::to_string(summary.myRounds) + " - "
                + std::to_string(summary.oppRounds);
            CenterText(g, score, 330.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 1.6f);
        }
    }
    // 「接続が切れました」「試合中止」には理由を1行出す（A2）。試合中止はスコアの代わりに、
    // 接続が切れたときはスコアの下に（4人戦は順位表の下に。見出しとスコアの間には入らない）
    if (const char* why = ReasonText(summary.reason))
    {
        const float y = (summary.type == ResultType::Cancelled) ? 330.0f
            : (summary.mode == GameMode::FreeForAll) ? 508.0f : 420.0f;
        CenterText(g, why, y, Rgba(1.0f, 1.0f, 1.0f, 1.0f), 0.8f);
    }
    // 成績（G3）はこの間（y=400〜520）に入れる

    int sec = (int)ceilf(remain > 0.0f ? remain : 0.0f);
    CenterText(g, UiText::BackToTitleIn(sec), 560.0f,
        Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.8f);
    CenterText(g, UiText::RESULT_CONFIRM, 600.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 0.8f);

    g.EndHUD();
}

SceneType ResultScene::GetNextScene() const
{
    return SceneType::Title;
}