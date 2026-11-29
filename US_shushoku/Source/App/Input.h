#pragma once

#include<Windows.h>
#include<vector>

class Input
{
public:
	/// @brief 入力欄に渡す1件（B2b）。ch は WM_CHAR の字（Backspace・Tab・Enter・Esc・Ctrl+V などの制御文字も来る）、
	///        key は WM_KEYDOWN の ← → Home End Delete（字にならないキー）。どちらか一方だけが入る
	struct TextEvent
	{
		wchar_t ch = 0;
		int key = 0;
	};

	/// @brief WindowProc から呼ぶ。字（WM_CHAR）を1つためる
	static void PushChar(wchar_t ch);
	/// @brief WindowProc から呼ぶ。入力欄で使う、字にならないキー（WM_KEYDOWN）を1つためる
	static void PushKey(int vk);
	/// @brief このフレームにたまった、入力欄に渡すキー。入力欄のある画面だけが読む
	static const std::vector<TextEvent>& TextEvents();
	/// @brief フレームの終わりに捨てる（読まなかった画面の分を、次の画面へ持ち越さない）
	static void ClearText();
	/// @brief 毎フレーム呼ぶ。掴んでいる間に閉じ込めが外れていたら貼り直す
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

	/// @brief 閉じ込め範囲を貼り直す。ウィンドウが動いた・サイズが変わったときと、毎フレームの Update から呼ぶ（同じ範囲なら何もしない）。
	static void RefreshClip();

	/// @brief 実際にマウスを掴んでいるか。視点操作の可否に使う。
	static bool IsMouseCaptured();

	/// @brief ゲームがマウスを掴みたいか（フォーカスが外れている間も）。試合中のタイトルバーのクリックを捨てるのに使う。
	static bool WantsCapture();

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
	static inline std::vector<TextEvent> textEvents;   ///< このフレームの入力欄向けのキー（B2b）
};