#include "Debug.h"
#include <iostream>
#include <Windows.h>

void Debug::Log(
    const std::string& text)
{
    std::cout << text << std::endl;
    OutputDebugStringA((text + "\n").c_str());
}
