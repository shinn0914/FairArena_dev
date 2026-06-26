#pragma once
#define UNICODE
#define _UNICODE
#include <Windows.h>
#include<cstdio>
#include"Input.h"
#include"Debug.h"

class Window
{
public:
    bool Create(HINSTANCE hInstance);

    HWND GetHWND() const;

private:
    static LRESULT CALLBACK WindowProc(
        HWND hwnd,
        UINT msg,
        WPARAM wParam,
        LPARAM lParam);

private:
    HWND hwnd = nullptr;
};