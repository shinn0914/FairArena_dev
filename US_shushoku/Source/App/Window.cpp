#include "App/Window.h"
#include"imgui_impl_win32.h"
#include"App/Input.h"
#include"App/DevTools.h"
#include"App/GameSettings.h"
#include<iostream>

namespace
{
    /// @brief ウィンドウがいちばん多く重なっている画面の全体（タスクバーの所も含む）
    RECT MonitorRectOf(HWND hwnd)
    {
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        return mi.rcMonitor;
    }

    /// @brief 枠付きのウィンドウの位置と大きさを決める。クライアント領域を cw x ch にしたいが、
    ///        作業領域（タスクバーを除いた所）に収まらなければ 16:9 のまま縮める。
    ///        左上は (x, y) に置き、作業領域からはみ出す分だけ内側へ寄せる
    RECT FitWindowedRect(const RECT& work, UINT dpi, int cw, int ch, int x, int y)
    {
        RECT frame{ 0, 0, 0, 0 };   // 枠とタイトルバーの厚み
        AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
        const int fw = frame.right - frame.left;
        const int fh = frame.bottom - frame.top;
        const int maxW = (work.right - work.left) - fw;
        const int maxH = (work.bottom - work.top) - fh;
        if (cw > maxW) { cw = maxW; ch = cw * 9 / 16; }
        if (ch > maxH) { ch = maxH; cw = ch * 16 / 9; }

        const int w = cw + fw;
        const int h = ch + fh;
        if (x + w > work.right)  x = work.right - w;
        if (y + h > work.bottom) y = work.bottom - h;
        if (x < work.left) x = work.left;
        if (y < work.top)  y = work.top;
        return RECT{ x, y, x + w, y + h };
    }

    /// @brief 枠付きの既定の位置と大きさ。クライアント領域は HUD と同じ 16:9 の 1280x720 に DPI の倍率を掛け
    ///        （125% の画面なら 1600x900。DPI に対応したので、掛けないと前より小さく見える）、作業領域の真ん中に置く
    RECT DefaultWindowedRect(HWND hwnd)
    {
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT& work = mi.rcWork;
        const UINT dpi = GetDpiForWindow(hwnd);
        RECT r = FitWindowedRect(work, dpi, MulDiv(1280, dpi, 96), MulDiv(720, dpi, 96), work.left, work.top);
        OffsetRect(&r, ((work.right - work.left) - (r.right - r.left)) / 2,
            ((work.bottom - work.top) - (r.bottom - r.top)) / 2);
        return r;
    }
}

bool Window::Create(HINSTANCE hInstance)
{
    AllocConsole();
    // ログは UTF-8（/utf-8 でビルドしている）。コンソールの既定は CP932 なので、
    // 合わせないと日本語が化ける
    SetConsoleOutputCP(CP_UTF8);

    // SubSystem=Windows では起動時 stdout が無効なため、
    // 一度でも書き込みに失敗していると cout に badbit が残り、
    // 繋ぎ直しても以降すべて捨てられる。明示的に解除する。
    FILE* fp = nullptr;
    freopen_s(&fp, "CONOUT$", "w", stdout);
    freopen_s(&fp, "CONOUT$", "w", stderr);
    std::ios::sync_with_stdio(true);
    std::cout.clear();
    std::cerr.clear();

    Debug::Log("Debug Console Start");

    WNDCLASS wc = {};

    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"DX11WindowClass";

    RegisterClass(&wc);

    hwnd = CreateWindowEx(
        0,
        wc.lpszClassName,
        L"FAIR ARENA",   // 作品名（タイトル画面と同じ）
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        1280,
        720,
        nullptr,
        nullptr,
        hInstance,
        nullptr);

    if (!hwnd)
    {
        return false;
    }

    // ========================================
    // RawInput登録
    // ========================================

    RAWINPUTDEVICE rid;

    rid.usUsagePage = 0x01;
    rid.usUsage = 0x02;
    rid.dwFlags = 0;
    rid.hwndTarget = hwnd;

    RegisterRawInputDevices(
        &rid,
        1,
        sizeof(rid));

    Input::AttachWindow(hwnd);

    // 見せる前に、表示の形（ウィンドウ／全画面）を設定に合わせる。スワップチェーンはこの大きさで作られる
    SyncDisplayMode();

    ShowWindow(hwnd, SW_SHOW);

    return true;
}

HWND Window::GetHWND() const
{
    return hwnd;
}

void Window::SyncDisplayMode()
{
    if (!hwnd) return;

    const int want = GameSettings::Get().displayMode;
    if (want != appliedMode)
    {
        if (want == GameSettings::DISPLAY_BORDERLESS) ApplyBorderless();
        else                                          ApplyWindowed();
        appliedMode = want;
        return;
    }

    // 全画面の間に解像度が変わったり、Win+Shift+←→ で別の画面へ移されたりしたら、いまの画面に合わせ直す。
    // 最小化の間は位置が (-32000,-32000) になるので見ない（合わせると勝手に元へ戻ってしまう）
    if (appliedMode == GameSettings::DISPLAY_BORDERLESS && !IsIconic(hwnd))
    {
        RECT now{};
        GetWindowRect(hwnd, &now);
        const RECT mon = MonitorRectOf(hwnd);
        if (!EqualRect(&now, &mon)) ApplyBorderless();
    }
}

void Window::ApplyBorderless()
{
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if (!(style & WS_POPUP))
    {
        // 枠付きで使っていたときだけ、戻す先として位置と大きさを覚える。
        // 全画面で起動したときの、作ったばかりでまだ見せていない位置は覚えない（戻すと 1280x720 の仮の位置に出てしまう）
        if (appliedMode == GameSettings::DISPLAY_WINDOW)
        {
            windowedPlacement.length = sizeof(windowedPlacement);
            hasWindowedPlacement = GetWindowPlacement(hwnd, &windowedPlacement) != FALSE;
        }
        SetWindowLongPtrW(hwnd, GWL_STYLE, (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
    }

    // 画面と同じ大きさの枠なしのウィンドウ。いちばん手前に固定（TOPMOST）はしない。Alt+Tab でほかの窓が普通に前へ出られるように
    const RECT r = MonitorRectOf(hwnd);
    SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
        SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    LogPlacement("borderless");
}

void Window::ApplyWindowed()
{
    // 全画面の間に別の画面へ移していたら、覚えた位置（前の画面）へは戻さず、いまの画面の真ん中に出す
    const bool sameMonitor = hasWindowedPlacement
        && MonitorFromRect(&windowedPlacement.rcNormalPosition, MONITOR_DEFAULTTONEAREST)
        == MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);

    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    SetWindowLongPtrW(hwnd, GWL_STYLE, (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);

    if (sameMonitor)
    {
        // 全画面にする前の位置と大きさへ（最大化していたなら最大化へ）戻す
        SetWindowPlacement(hwnd, &windowedPlacement);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    else
    {
        const RECT r = DefaultWindowedRect(hwnd);
        SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
            SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    LogPlacement("window");
}

void Window::LogPlacement(const char* mode) const
{
    RECT rc{};
    GetClientRect(hwnd, &rc);
    POINT origin{ 0, 0 };
    ClientToScreen(hwnd, &origin);
    char b[160];
    sprintf_s(b, "[Window] display=%s client=%ldx%ld at (%ld,%ld) dpi=%u",
        mode, rc.right - rc.left, rc.bottom - rc.top, origin.x, origin.y, GetDpiForWindow(hwnd));
    Debug::Log(b);
}

LRESULT CALLBACK Window::WindowProc(
    HWND hwnd,
    UINT msg,
    WPARAM wParam,
    LPARAM lParam)
{
    // ImGui にウィンドウメッセージを渡す（UI操作時のマウス/キー取得）
#if DEV_TOOLS
    extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
        HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
        return true;
#endif
    switch (msg)
    {
    case WM_DESTROY:
    {
        PostQuitMessage(0);
        return 0;
    }

    case WM_INPUT:
    {
        UINT dataSize = 0;

        // 必要サイズ取得
        GetRawInputData(
            (HRAWINPUT)lParam,
            RID_INPUT,
            nullptr,
            &dataSize,
            sizeof(RAWINPUTHEADER));

        BYTE* rawData = new BYTE[dataSize];

        // RawInput取得
        GetRawInputData(
            (HRAWINPUT)lParam,
            RID_INPUT,
            rawData,
            &dataSize,
            sizeof(RAWINPUTHEADER));

        RAWINPUT* raw =
            (RAWINPUT*)rawData;

        // マウス入力
        if (raw->header.dwType == RIM_TYPEMOUSE)
        {
            Input::SetMouseDelta(
                raw->data.mouse.lLastX,
                raw->data.mouse.lLastY);
        }

        delete[] rawData;

        return 0;
    }
    case WM_CLOSE:
    {
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_ACTIVATE:
    {
        // Windowsキーや Alt+Tab でフォーカスを失ったらカーソルを解放する。
        // 掴んだままだと他のウィンドウを操作できなくなる。
        Input::SetFocused(LOWORD(wParam) != WA_INACTIVE);
        return 0;
    }

    case WM_MOVE:
    case WM_SIZE:
    {
        Input::RefreshClip();   // ウィンドウが動いたら閉じ込め範囲を貼り直す
        break;                  // 既定処理にも通す
    }

    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
    {
        // 試合中（ゲームがマウスを掴みたい間）は、タイトルバー・枠・最小化と最大化のボタンの左クリックを捨てる。
        // 既定の処理に通すと、ボタンを離すまで Windows の移動・大きさ変えのループに入り、ゲームが止まる（N2b の比べっこで 0.5 秒）。
        // 「今掴んでいるか」では見ない。ほかの窓からタイトルバーを押して戻るときは、まだ掴み直す前にこのクリックが来て、
        // 移動のループの中で前に出ていた（試しで 1.4 秒止まった）。そのときは移動させず、前に出すだけにする。閉じるボタンだけは通す
        if (Input::WantsCapture() && wParam != HTCLOSE)
        {
            if (GetForegroundWindow() != hwnd) SetForegroundWindow(hwnd);
            return 0;
        }
        break;
    }

    case WM_CHAR:
    {
        // 入力欄の字（B2b）。入力欄が英数字と記号だけを拾う（IME の日本語は来ても捨てる）
        Input::PushChar((wchar_t)wParam);
        return 0;
    }

    case WM_KEYDOWN:
    {
        // 入力欄の中で字にならないキー（カーソルの移動と Delete）。押し続けたときの繰り返しも来る
        if (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_HOME || wParam == VK_END || wParam == VK_DELETE)
            Input::PushKey((int)wParam);
        break;
    }

    case WM_SYSKEYDOWN:
    {
        // Alt+Enter で ウィンドウ ↔ 全画面（ボーダーレス）。反映は次のフレームの SyncDisplayMode。
        // DXGI が持っている Alt+Enter（排他的な全画面への切り替え）は Graphics で切ってある
        if (wParam == VK_RETURN && (HIWORD(lParam) & KF_ALTDOWN) && !(HIWORD(lParam) & KF_REPEAT))
        {
            auto& s = GameSettings::Get();
            s.displayMode = (s.displayMode == GameSettings::DISPLAY_BORDERLESS)
                ? GameSettings::DISPLAY_WINDOW : GameSettings::DISPLAY_BORDERLESS;
            s.Save();
            return 0;
        }
        break;
    }

    case WM_SYSCHAR:
    {
        if (wParam == VK_RETURN) return 0;   // Alt+Enter の警告音を鳴らさない
        break;
    }

    case WM_DPICHANGED:
    {
        // 枠付きのまま DPI の違う画面へ移した。Windows が勧める大きさ（見た目の大きさが変わらない）にするが、
        // 125% の 1600x900 は 150% の画面では 1920x1080 になってはみ出すので、移った先の作業領域に収める。
        // 全画面の間は SyncDisplayMode が画面に合わせ直すので何もしない
        if (!(GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_POPUP))
        {
            const RECT* s = reinterpret_cast<const RECT*>(lParam);
            const UINT dpi = HIWORD(wParam);
            MONITORINFO mi{ sizeof(mi) };
            GetMonitorInfoW(MonitorFromRect(s, MONITOR_DEFAULTTONEAREST), &mi);
            RECT frame{ 0, 0, 0, 0 };
            AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
            const RECT r = FitWindowedRect(mi.rcWork, dpi,
                (s->right - s->left) - (frame.right - frame.left),
                (s->bottom - s->top) - (frame.bottom - frame.top), s->left, s->top);
            SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    }

    // ========================================
    // 標準ウィンドウ処理
    // ========================================

    return DefWindowProc(
        hwnd,
        msg,
        wParam,
        lParam);
}