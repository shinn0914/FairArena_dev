#include "Input.h"

bool Input::KeyDown(int key)
{
    return GetAsyncKeyState(key) & 0x8000;
}

void Input::Update()
{
    if (GetAsyncKeyState(VK_ESCAPE) & 0x0001)
    {
        mouseCaptured = false;

        ShowCursor(TRUE);
        // ========================================
        // カーソル解放
        // ========================================

        ClipCursor(nullptr);
    }


    // 左クリックでFPS復帰
    if (!mouseCaptured &&
        (GetAsyncKeyState(VK_LBUTTON) & 0x0001))
    {
        mouseCaptured = true;

        ShowCursor(FALSE);
        // ========================================
        // ウィンドウ内へ閉じ込め
        // ========================================

        RECT rect;

        HWND hwnd = GetForegroundWindow();

        GetClientRect(hwnd, &rect);

        POINT ul =
        {
            rect.left,
            rect.top
        };

        POINT lr =
        {
            rect.right,
            rect.bottom
        };

        ClientToScreen(hwnd, &ul);
        ClientToScreen(hwnd, &lr);

        rect.left = ul.x;
        rect.top = ul.y;

        rect.right = lr.x;
        rect.bottom = lr.y;

        ClipCursor(&rect);
    }
}

LONG Input::GetMouseDeltaX()
{
    LONG value = deltaX;

    deltaX = 0;

    return value;
}

LONG Input::GetMouseDeltaY()
{
    LONG value = deltaY;

    deltaY = 0;

    return value;
}

void Input::GetMouseDelta(LONG& x, LONG& y)
{
    x = deltaX;
    y = deltaY;

    deltaX = 0;
    deltaY = 0;
}

void Input::SetMouseDelta(LONG x, LONG y)
{
    deltaX += x;
    deltaY += y;
}

bool Input::IsMouseCaptured()
{
    return mouseCaptured;
}

void Input::ToggleMouseCapture()
{
    mouseCaptured = !mouseCaptured;
}
