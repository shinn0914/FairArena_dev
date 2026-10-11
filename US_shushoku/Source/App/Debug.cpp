#include "App/Debug.h"
#include <iostream>
#include <Windows.h>

void Debug::Log(
    const std::string& text)
{
    std::cout << text << std::endl;

    // 文字列は UTF-8。OutputDebugStringA は CP932 として読むので化ける。
    // UTF-16 に直して W 版で渡す
    std::string line = text + "\n";
    int len = MultiByteToWideChar(CP_UTF8, 0, line.data(), (int)line.size(), nullptr, 0);
    if (len > 0)
    {
        std::wstring w(len, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, line.data(), (int)line.size(), &w[0], len);
        OutputDebugStringW(w.c_str());
    }
}
