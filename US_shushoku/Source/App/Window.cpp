#include "App/Window.h"
#include"imgui_impl_win32.h"
#include"App/Input.h"
#include"App/DevTools.h"
#include<iostream>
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

    ShowWindow(hwnd, SW_SHOW);

    return true;
}

HWND Window::GetHWND() const
{
    return hwnd;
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