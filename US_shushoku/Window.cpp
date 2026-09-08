#include "Window.h"
#include"imgui_impl_win32.h"
#include"Input.h"
bool Window::Create(HINSTANCE hInstance)
{
    AllocConsole();

    FILE* fp;

    freopen_s(
        &fp,
        "CONOUT$",
        "w",
        stdout);
    Debug::Log("Debug Console Start");

    WNDCLASS wc = {};

    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"DX11WindowClass";

    RegisterClass(&wc);

    hwnd = CreateWindowEx(
        0,
        wc.lpszClassName,
        L"DirectX11 FPS Framework",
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
    extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
        HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
        return true;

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