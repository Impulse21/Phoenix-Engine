#include <PhxEngine/Platform/SystemTime.h>

#include <windows.h>

using namespace phx::platform;

namespace
{
    double g_tick_delta = 0.0;
}

void SystemTime::Initialize()
{
    LARGE_INTEGER frequency;
    PHX_ASSERT(QueryPerformanceFrequency(&frequency) && "Unable to query performance counter frequency");
    g_tick_delta = 1.0 / static_cast<double>(frequency.QuadPart);
}

int64_t SystemTime::GetCurrentTick()
{
    LARGE_INTEGER current_tick;
    PHX_ASSERT(QueryPerformanceCounter(&current_tick) && "Unable to query performance counter value");
    return static_cast<int64_t>(current_tick.QuadPart);
}

double SystemTime::GetTickDelta()
{
    return g_tick_delta;
}

void SystemTime::SleepUntilTick(int64_t tick)
{
    const int64_t remaining_ticks = tick - GetCurrentTick();
    if (remaining_ticks <= 0)
        return;

    const double remaining_sec = static_cast<double>(remaining_ticks) * g_tick_delta;

    thread_local HANDLE s_timer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

    if (s_timer)
    {
        LARGE_INTEGER due_time;
        due_time.QuadPart = -static_cast<LONGLONG>(remaining_sec * 1e7);
        if (SetWaitableTimer(s_timer, &due_time, 0, nullptr, nullptr, FALSE))
        {
            WaitForSingleObject(s_timer, INFINITE);
            return;
        }
    }

    Sleep(static_cast<DWORD>(remaining_sec * 1000.0));
}
