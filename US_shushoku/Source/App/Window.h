#pragma once
#define UNICODE
#define _UNICODE
#include <Windows.h>
#include<cstdio>
#include"App/Input.h"
#include"App/Debug.h"

class Window
{
public:
    bool Create(HINSTANCE hInstance);

    HWND GetHWND() const;

    /// @brief 表示の形（ウィンドウ／全画面）を GameSettings に合わせる。毎フレーム呼ぶ（同じなら何もしない）。
    ///        全画面の間に解像度が変わったり別の画面へ移されたりしたら、いまの画面に合わせ直す
    void SyncDisplayMode();

private:
    static LRESULT CALLBACK WindowProc(
        HWND hwnd,
        UINT msg,
        WPARAM wParam,
        LPARAM lParam);

    /// @brief 枠付きにする。全画面にする前の位置と大きさへ戻す（初めてなら 1280x720 に DPI の倍率を掛けた大きさで真ん中へ）
    void ApplyWindowed();
    /// @brief 枠を外して、いまいる画面の全体を覆う
    void ApplyBorderless();
    /// @brief 切り替えた結果をログに出す（確かめる用）
    void LogPlacement(const char* mode) const;

private:
    HWND hwnd = nullptr;
    int  appliedMode = -1;                ///< 反映済みの GameSettings::DisplayMode。-1 はまだ
    WINDOWPLACEMENT windowedPlacement{};  ///< 全画面にする前の枠付きの位置と大きさ（最大化していたかも）
    bool hasWindowedPlacement = false;
};