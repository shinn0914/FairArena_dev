#include "App/Input.h"

namespace
{
    /// @brief ShowCursor は参照カウントなので、境界まで回して確実に目的の状態にする。
    void ApplyCursorVisible(bool visible)
    {
        if (visible) { while (ShowCursor(TRUE) < 0) {} }
        else { while (ShowCursor(FALSE) >= 0) {} }
    }
}

bool Input::KeyDown(int key)
{
    return GetAsyncKeyState(key) & 0x8000;
}

void Input::Update()
{
    // 捕捉の切り替えはシーンとウィンドウメッセージが決めるので、ここでは何もしない
}

void Input::AttachWindow(HWND hwnd)
{
    targetHwnd = hwnd;
}

void Input::SetWantCapture(bool want)
{
    wantCapture = want;
    Apply();
}

void Input::SetFocused(bool f)
{
    focused = f;
    Apply();
}

void Input::Apply()
{
    // フォーカスが無い間は掴まない。Windowsキーや Alt+Tab で自動的に解放される
    bool want = wantCapture && focused && !captureDisabled;
    if (want == captured) return;
    captured = want;

    ApplyCursorVisible(!captured);
    if (captured) RefreshClip();
    else          ClipCursor(nullptr);
}

void Input::DisableCapture()
{
    captureDisabled = true;
    Apply();
}

void Input::RefreshClip()
{
    if (!captured || !targetHwnd) return;

    // GetForegroundWindow ではなく登録済みのウィンドウを使う。
    // フォーカスが他へ移った瞬間に別ウィンドウへ閉じ込めてしまうため。
    RECT rc;
    GetClientRect(targetHwnd, &rc);

    POINT ul{ rc.left, rc.top };
    POINT lr{ rc.right, rc.bottom };
    ClientToScreen(targetHwnd, &ul);
    ClientToScreen(targetHwnd, &lr);

    RECT screen{ ul.x, ul.y, lr.x, lr.y };
    ClipCursor(&screen);
}

bool Input::IsMouseCaptured()
{
    return captured;
}

HWND Input::GetWindow()
{
    return targetHwnd;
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