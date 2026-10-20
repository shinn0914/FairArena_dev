#pragma once

#include<Windows.h>

class Input
{
public:
	static void Update();

	static bool KeyDown(int key);

	//RawInputマウス移動量
	static LONG GetMouseDeltaX();
	static LONG GetMouseDeltaY();

	static void GetMouseDelta(LONG& x, LONG& y);

	static void SetMouseDelta(LONG x, LONG y);

	/// @brief ClipCursor の対象ウィンドウを登録する。起動時に1度呼ぶ。
	static void AttachWindow(HWND hwnd);

	/// @brief ゲーム側がマウスを掴みたいかを設定する。オプション表示中は false。
	static void SetWantCapture(bool want);

	/// @brief ウィンドウがアクティブかを通知する。WindowProc から呼ぶ。
	static void SetFocused(bool focused);

	/// @brief ウィンドウが動いた・サイズが変わったときに閉じ込め範囲を貼り直す。
	static void RefreshClip();

	/// @brief 実際にマウスを掴んでいるか。視点操作の可否に使う。
	static bool IsMouseCaptured();

	/// @brief 登録済みのウィンドウハンドル。カーソル座標の変換に使う。
	static HWND GetWindow();

	/// @brief 開発用：マウスを掴まないようにする（試験のクライアントを横で動かすとき。--no-capture）
	static void DisableCapture();

private:
	/// @brief wantCapture と focused から実際の捕捉状態を決めて反映する。
	static void Apply();

	static inline LONG deltaX = 0;
	static inline LONG deltaY = 0;

	static inline HWND targetHwnd = nullptr;
	static inline bool wantCapture = false;  ///< ゲーム側の要求
	static inline bool focused = true;       ///< ウィンドウがアクティブか
	static inline bool captured = false;     ///< 実際に掴んでいるか
	static inline bool captureDisabled = false;  ///< 開発用。true なら何があっても掴まない
};