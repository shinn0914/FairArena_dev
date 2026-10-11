#include "App/Timer.h"
Timer::Timer()
{
    previous = std::chrono::steady_clock::now();
}

void Timer::Update()
{
    auto current = std::chrono::steady_clock::now();
    deltaTime = std::chrono::duration<float>(current - previous).count();
    previous = current;

    // フレーム時間の上限：裏画面/ロード等のスパイクで物理が破綻するのを防ぐ
    if (deltaTime > 0.05f) deltaTime = 0.05f;   // 20fps 相当で頭打ち
}

float Timer::DeltaTime() const
{
    return deltaTime;
}

float Timer::GetFPS() const
{
    return 1.0f / deltaTime;
}
