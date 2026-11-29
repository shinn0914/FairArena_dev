/**
 * @file AccountScene.cpp
 * @brief AccountScene の実装（B2b）。
 */
#include "Scene/AccountScene.h"
#include "Network/PlayerAccount.h"
#include "UI/UiParts.h"
#include "UI/UiText.h"
#include <algorithm>

namespace
{
    constexpr float MIN_AGE = 0.3f;         ///< 開いてすぐのクリック・キーは拾わない（UiParts::PressGate と同じ長さ）
    constexpr float COL_X = 390.0f;         ///< 入力欄とボタンの左端（幅 500 を画面の真ん中に）
    constexpr float COL_W = 500.0f;
    constexpr float HALF_W = 240.0f;        ///< 2つ並べるボタンの幅
    constexpr float RIGHT_X = COL_X + COL_W - HALF_W;   ///< 右のボタンの左端
    constexpr float BUTTON_H = 50.0f;
    constexpr float ROW4[4] = { 128.0f, 214.0f, 300.0f, 386.0f };   ///< 欄が4つのページ（登録・復旧）の箱の y

    /// @brief ログイン ID・表示名の形（サーバーと同じ：英数字と _、3〜16文字）
    bool ValidName(const std::string& s)
    {
        if (s.size() < 3 || s.size() > 16) return false;
        for (char c : s)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
        return true;
    }

    /// @brief パスワードの形（サーバーと同じ：空白を除く英数字と記号、8〜64文字）
    bool ValidPassword(const std::string& s)
    {
        if (s.size() < 8 || s.size() > 64) return false;
        for (char c : s)
            if (c < 0x21 || c > 0x7E) return false;
        return true;
    }

    /// @brief 復旧コードの字の数（- を除く）
    size_t CodeLetters(const std::string& s)
    {
        return (size_t)std::count_if(s.begin(), s.end(), [](char c) { return c != '-'; });
    }

    bool Hit(float x, float y, float w, float h, float mx, float my)
    {
        return mx >= x && mx <= x + w && my >= y && my <= y + h;
    }
}

AccountScene::AccountScene(Graphics&)
{
    Open(PlayerAccount::Get().LoggedIn() ? Page::Account : Page::Login);
}

void AccountScene::Open(Page p)
{
    using Kind = UiParts::TextField::Kind;
    page = p;
    age = 0.0f;
    focus = 0;
    message.clear();
    switch (p)
    {
    case Page::Login:
        loginId.Setup(Kind::Name, 16, COL_X, 170.0f, COL_W);
        password.Setup(Kind::Password, 64, COL_X, 264.0f, COL_W);
        break;
    case Page::Register:
        loginId.Setup(Kind::Name, 16, COL_X, ROW4[0], COL_W);
        displayName.Setup(Kind::Name, 16, COL_X, ROW4[1], COL_W);
        password.Setup(Kind::Password, 64, COL_X, ROW4[2], COL_W);
        password2.Setup(Kind::Password, 64, COL_X, ROW4[3], COL_W);
        break;
    case Page::Recover:
        loginId.Setup(Kind::Name, 16, COL_X, ROW4[0], COL_W);
        code.Setup(Kind::Code, 24, COL_X, ROW4[1], COL_W);
        password.Setup(Kind::Password, 64, COL_X, ROW4[2], COL_W);
        password2.Setup(Kind::Password, 64, COL_X, ROW4[3], COL_W);
        break;
    case Page::Account:
        newName.Setup(Kind::Name, 16, COL_X, 360.0f, 360.0f);
        PlayerAccount::Get().RefreshMe(10.0f);
        break;
    case Page::Delete:
        password.Setup(Kind::Password, 64, COL_X, 300.0f, COL_W);
        break;
    case Page::Code:
        break;
    }
}

int AccountScene::Fields(UiParts::TextField* out[4], const char* labels[4])
{
    switch (page)
    {
    case Page::Login:
        out[0] = &loginId;  labels[0] = UiText::ACC_FIELD_LOGIN_ID;
        out[1] = &password; labels[1] = UiText::ACC_FIELD_PASSWORD;
        return 2;
    case Page::Register:
        out[0] = &loginId;     labels[0] = UiText::ACC_FIELD_LOGIN_ID_NEW;
        out[1] = &displayName; labels[1] = UiText::ACC_FIELD_NAME_NEW;
        out[2] = &password;    labels[2] = UiText::ACC_FIELD_PASSWORD_NEW;
        out[3] = &password2;   labels[3] = UiText::ACC_FIELD_PASSWORD_AGAIN;
        return 4;
    case Page::Recover:
        out[0] = &loginId;   labels[0] = UiText::ACC_FIELD_LOGIN_ID;
        out[1] = &code;      labels[1] = UiText::ACC_FIELD_CODE;
        out[2] = &password;  labels[2] = UiText::ACC_FIELD_NEW_PASSWORD;
        out[3] = &password2; labels[3] = UiText::ACC_FIELD_PASSWORD_AGAIN;
        return 4;
    case Page::Account:
        out[0] = &newName; labels[0] = UiText::ACC_FIELD_RENAME;
        return 1;
    case Page::Delete:
        out[0] = &password; labels[0] = UiText::ACC_FIELD_CONFIRM_PASSWORD;
        return 1;
    default:
        return 0;
    }
}

int AccountScene::Buttons(Button out[6]) const
{
    switch (page)
    {
    case Page::Login:
        out[0] = { COL_X, 326.0f, COL_W, 32.0f, Action::Remember, Style::Check, UiText::ACC_REMEMBER };
        out[1] = { COL_X, 416.0f, COL_W, BUTTON_H, Action::Submit, Style::Primary, UiText::ACC_DO_LOGIN };
        out[2] = { COL_X, 486.0f, HALF_W, 40.0f, Action::ToRegister, Style::Link, UiText::ACC_REGISTER };
        out[3] = { RIGHT_X, 486.0f, HALF_W, 40.0f, Action::ToRecover, Style::Link, UiText::ACC_FORGOT };
        return 4;
    case Page::Register:
    case Page::Recover:
        out[0] = { COL_X, 446.0f, COL_W, 32.0f, Action::Remember, Style::Check, UiText::ACC_REMEMBER };
        out[1] = { COL_X, 524.0f, COL_W, BUTTON_H, Action::Submit, Style::Primary,
                   page == Page::Register ? UiText::ACC_DO_REGISTER : UiText::ACC_DO_RECOVER };
        out[2] = { COL_X + 100.0f, 592.0f, COL_W - 200.0f, 40.0f, Action::ToLogin, Style::Link, UiText::ACC_BACK_TO_LOGIN };
        return 3;
    case Page::Code:
        out[0] = { COL_X, 430.0f, HALF_W, BUTTON_H, Action::Copy, Style::Normal, UiText::ACC_DO_COPY };
        out[1] = { RIGHT_X, 430.0f, HALF_W, BUTTON_H, Action::Noted, Style::Primary, UiText::ACC_DO_NOTED };
        return 2;
    case Page::Account:
        out[0] = { 760.0f, 360.0f, 130.0f, UiParts::TextField::HEIGHT, Action::Submit, Style::Normal, UiText::ACC_DO_RENAME };
        out[1] = { COL_X, 470.0f, HALF_W, BUTTON_H, Action::Logout, Style::Normal, UiText::ACC_DO_LOGOUT };
        out[2] = { RIGHT_X, 470.0f, HALF_W, BUTTON_H, Action::ToDelete, Style::Danger, UiText::ACC_DELETE_TITLE };
        return 3;
    case Page::Delete:
        out[0] = { COL_X, 410.0f, HALF_W, BUTTON_H, Action::Submit, Style::Danger, UiText::ACC_DO_DELETE };
        out[1] = { RIGHT_X, 410.0f, HALF_W, BUTTON_H, Action::ToAccount, Style::Normal, UiText::ACC_DO_CANCEL };
        return 2;
    }
    return 0;
}

void AccountScene::Update(float dt, Graphics&)
{
    time += dt;
    age += dt;
    PlayerAccount& acc = PlayerAccount::Get();

    // 頼んだことの結果（PlayerAccount が処理した後の、画面に出す分）
    PlayerAccount::Result res;
    if (ticket != 0 && acc.TakeResult(ticket, res))
    {
        ticket = 0;
        OnResult(res.ok, res.message, res.recoveryCode);
        if (finished) return;
    }

    // ログインが切れた（期限切れ・ほかの PC で復旧や削除をした）ら、アカウントのページからログインへ
    if ((page == Page::Account || page == Page::Delete) && !acc.LoggedIn() && ticket == 0)
    {
        ClearSecrets();
        Open(Page::Login);
        const std::string why = acc.TakeNotice();
        Say(why.empty() ? std::string(UiText::ACC_ERR_SESSION) : why, Tone::Error);
    }

    // ほかの窓で打ったキーとクリックは拾わない（Input::KeyDown はほかの窓の分も拾う）
    const bool front = (GetForegroundWindow() == Input::GetWindow());
    if (front && age >= MIN_AGE)
    {
        UiParts::TextField* fields[4] = {};
        const char* labels[4] = {};
        const int n = Fields(fields, labels);
        for (const Input::TextEvent& e : Input::TextEvents())
        {
            if (e.ch == 0x1B) { Back(); return; }   // Esc
            if (e.ch == 0x09)                        // Tab（Shift で逆）
            {
                if (n > 0) focus = (focus + ((GetKeyState(VK_SHIFT) & 0x8000) ? n - 1 : 1)) % n;
                continue;
            }
            if (e.ch == 0x0D)                        // Enter
            {
                // 復旧コードのページは Enter では進まない（送ったときの Enter を押したままでも、読み飛ばさないように）
                if (page != Page::Code) Submit();
                continue;
            }
            if (n > 0 && ticket == 0) fields[focus]->Apply(e);   // 送っている間は中身を変えない
        }
    }

    // クリック：入力欄なら字の入る先を移し、ボタンならその動き
    const bool down = front && Input::KeyDown(VK_LBUTTON);
    const bool click = down && !prevClick && age >= MIN_AGE;
    prevClick = down;
    float mx = 0.0f, my = 0.0f;
    if (!click || !UiParts::CursorToHud(mx, my)) return;
    UiParts::TextField* fields[4] = {};
    const char* labels[4] = {};
    const int n = Fields(fields, labels);
    for (int i = 0; i < n; ++i)
        if (fields[i]->Contains(mx, my)) { focus = i; return; }
    Button b[6];
    const int m = Buttons(b);
    for (int i = 0; i < m; ++i)
        if (Hit(b[i].x, b[i].y, b[i].w, b[i].h, mx, my)) { Do(b[i].action); return; }
}

void AccountScene::Do(Action a)
{
    if (ticket != 0) return;   // 送っている間は、ほかの動きをしない（ESC で閉じるのはよい）
    switch (a)
    {
    case Action::Submit:     Submit(); break;
    case Action::Remember:   remember = !remember; break;
    case Action::ToLogin:    ClearSecrets(); Open(Page::Login); break;
    case Action::ToRegister: ClearSecrets(); Open(Page::Register); break;
    case Action::ToRecover:  ClearSecrets(); Open(Page::Recover); break;
    case Action::ToDelete:   password.Clear(); Open(Page::Delete); break;
    case Action::ToAccount:  password.Clear(); Open(Page::Account); break;
    case Action::Copy:
        if (UiParts::CopyToClipboard(recoveryCode)) Say(UiText::ACC_CODE_COPIED, Tone::Good);
        break;
    case Action::Noted:
        // 控えた。入れた ID とパスワードでログインする（ログインのページで待つ）
        std::fill(recoveryCode.begin(), recoveryCode.end(), '\0');
        recoveryCode.clear();
        password2.Clear();
        code.Clear();
        Open(Page::Login);
        if (loginAfterCode)
        {
            loginAfterCode = false;
            ticket = PlayerAccount::Get().Login(loginId.text, password.text, remember);
            ticketPage = Page::Login;
            Say(UiText::ACC_LOGGING_IN, Tone::Info);
        }
        break;
    case Action::Logout:
        PlayerAccount::Get().Logout();
        finished = true;
        break;
    }
}

void AccountScene::Submit()
{
    if (ticket != 0) return;
    PlayerAccount& acc = PlayerAccount::Get();
    switch (page)
    {
    case Page::Login:
        if (loginId.text.empty() || password.text.empty()) { Say(UiText::ACC_ERR_EMPTY, Tone::Error); return; }
        ticket = acc.Login(loginId.text, password.text, remember);
        break;
    case Page::Register:
        if (!ValidName(loginId.text)) { Say(UiText::ACC_ERR_LOGIN_ID_RULE, Tone::Error); focus = 0; return; }
        if (!ValidName(displayName.text)) { Say(UiText::ACC_ERR_NAME_RULE, Tone::Error); focus = 1; return; }
        if (!ValidPassword(password.text)) { Say(UiText::ACC_ERR_PASSWORD_RULE, Tone::Error); focus = 2; return; }
        if (password.text != password2.text) { Say(UiText::ACC_ERR_PASSWORD_MISMATCH, Tone::Error); focus = 3; return; }
        ticket = acc.Register(loginId.text, password.text, displayName.text);
        break;
    case Page::Recover:
        if (!ValidName(loginId.text)) { Say(UiText::ACC_ERR_LOGIN_ID_RULE, Tone::Error); focus = 0; return; }
        if (CodeLetters(code.text) != 16) { Say(UiText::ACC_ERR_CODE_RULE, Tone::Error); focus = 1; return; }
        if (!ValidPassword(password.text)) { Say(UiText::ACC_ERR_PASSWORD_RULE, Tone::Error); focus = 2; return; }
        if (password.text != password2.text) { Say(UiText::ACC_ERR_PASSWORD_MISMATCH, Tone::Error); focus = 3; return; }
        ticket = acc.Recover(loginId.text, code.text, password.text);
        break;
    case Page::Account:
        if (!ValidName(newName.text)) { Say(UiText::ACC_ERR_NAME_RULE, Tone::Error); return; }
        ticket = acc.ChangeDisplayName(newName.text);
        break;
    case Page::Delete:
        if (password.text.empty()) { Say(UiText::ACC_ERR_NO_PASSWORD, Tone::Error); return; }
        ticket = acc.Delete(password.text);
        break;
    case Page::Code:
        return;
    }
    ticketPage = page;
    Say(UiText::ACC_SENDING, Tone::Info);
}

void AccountScene::OnResult(bool ok, const std::string& text, const std::string& newCode)
{
    if (!ok)
    {
        Say(text, Tone::Error);
        if (ticketPage == Page::Delete) password.Clear();
        return;
    }
    switch (ticketPage)
    {
    case Page::Login:
    case Page::Delete:
        ClearSecrets();
        finished = true;   // タイトルへ（削除したときは、タイトルが知らせを出す）
        break;
    case Page::Register:
    case Page::Recover:
        recoveryCode = newCode;
        loginAfterCode = true;
        Open(Page::Code);
        break;
    case Page::Account:
        newName.Clear();
        Say(text, Tone::Good);
        break;
    case Page::Code:
        break;
    }
}

void AccountScene::Back()
{
    switch (page)
    {
    case Page::Login:
    case Page::Account:
        ClearSecrets();
        finished = true;
        break;
    case Page::Register:
    case Page::Recover:
        if (ticket != 0) return;   // 送っている間は戻らない（返事で復旧コードのページを開くため）
        ClearSecrets();
        Open(Page::Login);
        break;
    case Page::Delete:
        if (ticket != 0) return;
        password.Clear();
        Open(Page::Account);
        break;
    case Page::Code:
        break;   // 「控えた」を押すまで進まない
    }
}

void AccountScene::ClearSecrets()
{
    password.Clear();
    password2.Clear();
    code.Clear();
    std::fill(recoveryCode.begin(), recoveryCode.end(), '\0');
    recoveryCode.clear();
    loginAfterCode = false;
}

void AccountScene::DrawButton(Graphics& g, const Button& b, bool hot) const
{
    using namespace UiParts;
    const bool busy = (ticket != 0);
    if (b.style == Style::Check)
    {
        // チェックの箱と、その右の文
        g.HudRect(b.x, b.y + 3.0f, 26.0f, 26.0f, hot ? Rgba(1.0f, 0.85f, 0.4f, 1.0f) : Rgba(0.6f, 0.65f, 0.75f, 1.0f));
        g.HudRect(b.x + 2.0f, b.y + 5.0f, 22.0f, 22.0f, Rgba(0.04f, 0.05f, 0.08f, 1.0f));
        if (remember) g.HudRect(b.x + 6.0f, b.y + 9.0f, 14.0f, 14.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f));
        g.HudText(b.label, b.x + 38.0f, b.y + 1.0f, Rgba(0.85f, 0.87f, 0.92f, 1.0f), 0.55f);
        return;
    }

    const char* label = (busy && b.action == Action::Submit) ? UiText::ACC_SENDING : b.label;
    const float scale = (b.style == Style::Link) ? 0.6f : 0.65f;
    DirectX::XMVECTORF32 fg = Rgba(1.0f, 1.0f, 1.0f, 1.0f);
    switch (b.style)
    {
    case Style::Primary:
        g.HudRect(b.x, b.y, b.w, b.h, busy ? Rgba(0.45f, 0.38f, 0.18f, 1.0f)
            : hot ? Rgba(1.0f, 0.86f, 0.42f, 1.0f) : Rgba(0.95f, 0.78f, 0.3f, 1.0f));
        fg = Rgba(0.08f, 0.08f, 0.1f, 1.0f);
        break;
    case Style::Danger:
        g.HudRect(b.x, b.y, b.w, b.h, hot ? Rgba(0.82f, 0.24f, 0.22f, 1.0f) : Rgba(0.62f, 0.16f, 0.16f, 1.0f));
        break;
    case Style::Normal:
        g.HudRect(b.x, b.y, b.w, b.h, Rgba(0.0f, 0.0f, 0.0f, hot ? 0.8f : 0.45f));
        if (hot) fg = Rgba(1.0f, 0.85f, 0.4f, 1.0f);
        break;
    default:   // Link：文字だけ
        fg = hot ? Rgba(1.0f, 0.85f, 0.4f, 1.0f) : Rgba(0.6f, 0.65f, 0.75f, 1.0f);
        break;
    }
    const DirectX::XMFLOAT2 size = g.HudMeasure(label, scale);
    g.HudText(label, b.x + (b.w - size.x) * 0.5f, b.y + (b.h - size.y) * 0.5f, fg, scale);
}

void AccountScene::Draw(Graphics& g)
{
    using namespace UiParts;
    const auto GRAY = Rgba(0.6f, 0.65f, 0.75f, 1.0f);
    const auto WHITE = Rgba(1.0f, 1.0f, 1.0f, 1.0f);
    const PlayerAccount& acc = PlayerAccount::Get();
    g.BeginHUD();

    // 見出しと、ページごとの文
    float messageY = 378.0f;
    switch (page)
    {
    case Page::Login:
        CenterText(g, UiText::ACC_LOGIN, 60.0f, WHITE, 1.1f);
        break;
    case Page::Register:
        CenterText(g, UiText::ACC_REGISTER, 30.0f, WHITE, 1.0f);
        messageY = 488.0f;
        break;
    case Page::Recover:
        CenterText(g, UiText::ACC_RECOVER, 30.0f, WHITE, 1.0f);
        messageY = 488.0f;
        break;
    case Page::Code:
    {
        CenterText(g, UiText::ACC_CODE_TITLE, 60.0f, WHITE, 1.1f);
        CenterText(g, UiText::ACC_CODE_NOTE1, 170.0f, GRAY, 0.55f);
        CenterText(g, UiText::ACC_CODE_NOTE2, 206.0f, GRAY, 0.55f);
        // コードの箱は、コードの幅に合わせて真ん中に置く
        const float codeW = g.HudMeasure(recoveryCode, 1.3f).x + 80.0f;
        g.HudRect((SCREEN_W - codeW) * 0.5f, 270.0f, codeW, 104.0f, Rgba(0.04f, 0.05f, 0.08f, 0.95f));
        CenterText(g, recoveryCode, 280.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 1.3f);
        messageY = 500.0f;
        break;
    }
    case Page::Account:
    {
        CenterText(g, UiText::ACC_ACCOUNT, 40.0f, WHITE, 1.0f);
        CenterText(g, UiText::AccNameLine(acc.DisplayName()), 120.0f, WHITE, 0.8f);
        if (acc.HasMe())
        {
            CenterText(g, acc.Season(), 172.0f, GRAY, 0.55f);
            for (int i = 0; i < 3; ++i)
            {
                const PlayerAccount::ModeInfo& m = acc.Mode(i);
                const std::string rank = m.placementsLeft > 0 ? UiText::Placement(m.placementsLeft) : UiText::TierText(m.tier, m.division);
                CenterText(g, std::string(UiText::ModeName((GameMode)i)) + "　" + rank + "　" + UiText::ModeRecord(m.matches, m.wins),
                    208.0f + 35.0f * i, WHITE, 0.6f);
            }
        }
        else CenterText(g, acc.LoadingMe() ? UiText::ACC_ME_LOADING : UiText::ACC_ME_OFFLINE, 208.0f, GRAY, 0.55f);
        messageY = 420.0f;
        break;
    }
    case Page::Delete:
        CenterText(g, UiText::ACC_DELETE_TITLE, 60.0f, WHITE, 1.1f);
        CenterText(g, UiText::ACC_DELETE_NOTE1, 160.0f, Rgba(1.0f, 0.55f, 0.5f, 1.0f), 0.6f);
        CenterText(g, UiText::ACC_DELETE_NOTE2, 198.0f, GRAY, 0.55f);
        messageY = 364.0f;
        break;
    }

    // 入力欄
    UiParts::TextField* fields[4] = {};
    const char* labels[4] = {};
    const int n = Fields(fields, labels);
    for (int i = 0; i < n; ++i) fields[i]->Draw(g, labels[i], i == focus, time);

    // ボタン（カーソルが乗っていれば明るく）
    float mx = -1.0f, my = -1.0f;
    const bool front = (GetForegroundWindow() == Input::GetWindow());
    if (!front || !CursorToHud(mx, my)) mx = my = -1.0f;
    Button b[6];
    const int m = Buttons(b);
    for (int i = 0; i < m; ++i) DrawButton(g, b[i], Hit(b[i].x, b[i].y, b[i].w, b[i].h, mx, my));

    // 一言（失敗の理由・送っている・うまくいった）
    if (!message.empty())
    {
        const auto color = tone == Tone::Error ? Rgba(1.0f, 0.5f, 0.45f, 1.0f)
            : tone == Tone::Good ? Rgba(0.55f, 0.88f, 0.6f, 1.0f) : GRAY;
        CenterText(g, message, messageY, color, 0.55f);
    }

    CenterText(g, page == Page::Code ? UiText::ACC_CODE_KEYS : UiText::ACC_KEYS, 664.0f, GRAY, 0.5f);
    g.EndHUD();
}