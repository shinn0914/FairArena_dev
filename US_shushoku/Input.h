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

	static void GetMouseDelta(
		LONG& x,
		LONG& y);

	static void SetMouseDelta(LONG x, LONG y);

	//FPS用マウス有効/無効
	static bool IsMouseCaptured();

	static void ToggleMouseCapture();

private:

	static inline LONG deltaX = 0;
	static inline LONG deltaY = 0;

	static inline bool mouseCaptured = true;

};

