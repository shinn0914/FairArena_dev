#pragma once
#include <chrono>

class Timer
{
public:
    Timer();

    void Update();

    float DeltaTime() const;

    float GetFPS() const;

private:
    std::chrono::steady_clock::time_point previous;

    float deltaTime = 0.0f;
};

