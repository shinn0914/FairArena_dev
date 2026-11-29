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
    // 捕捉の切り替えはシーンとウィンドウメッセージが決める。ここでは、掴んでいる間の閉じ込めが外れていないかだけを毎フレーム見る。
    // ほかのアプリや Windows（UAC の画面・画面の構成の変化など）が閉じ込めを外すことがあり、
    // 外れたままタイトルバーを押すと Windows の移動のループに入り、離すまでゲームが止まる（N2b の比べっこで 0.5 秒止まった）
    if (captured && targetHwnd && GetForegroundWindow() == targetHwnd) RefreshClip();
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
    // 最小化の間などは大きさが 0 になる。0 の範囲に閉じ込めるとカーソルが1点に止まるので貼らない
    if (screen.right <= screen.left || screen.bottom <= screen.top) return;
    // 毎フレーム呼ばれるので、もう同じ範囲に閉じ込めていれば貼り直さない
    RECT now{};
    if (GetClipCursor(&now) && EqualRect(&now, &screen)) return;
    ClipCursor(&screen);
}

bool Input::IsMouseCaptured()
{
    return captured;
}

bool Input::WantsCapture()
{
    return wantCapture && !captureDisabled;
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

void Input::PushChar(wchar_t ch)
{
    if (textEvents.size() < 256) textEvents.push_back({ ch, 0 });   // 1フレームで読みきれないほどはためない
}

void Input::PushKey(int vk)
{
    if (textEvents.size() < 256) textEvents.push_back({ 0, vk });
}

const std::vector<Input::TextEvent>& Input::TextEvents()
{
    return textEvents;
}

void Input::ClearText()
{
    textEvents.clear();
}