#include "Timer.h"
Timer::Timer()
{
    previous = std::chrono::steady_clock::now();
}

void Timer::Update()
{
    auto current = std::chrono::steady_clock::now();

    deltaTime =
        std::chrono::duration<float>(
            current - previous).count();

    previous = current;
}

float Timer::DeltaTime() const
{
    return deltaTime;
}

float Timer::GetFPS() const
{
    return 1.0f / deltaTime;
}
