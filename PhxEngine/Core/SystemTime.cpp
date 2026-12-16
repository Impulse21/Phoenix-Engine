#include "SystemTime.h"

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#endif

namespace
{
    // Spin-loop hint: lowers power and frees the sibling hyperthread while spinning.
    inline void CpuPause()
    {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
        _mm_pause();
#endif
    }
}

namespace phx
{
    void SystemTime::Initialize()
    {
        platform::SystemTime::Initialize();
    }

    int64_t SystemTime::GetCurrentTick()
    {
        return platform::SystemTime::GetCurrentTick();
    }

    void SystemTime::BusyLoopSleep(float sleepTime)
    {
        const int64_t final_tick = static_cast<int64_t>(static_cast<double>(sleepTime) / platform::SystemTime::GetTickDelta()) + GetCurrentTick();
        while (GetCurrentTick() < final_tick);
    }

    void SystemTime::WaitUntilTick(int64_t deadline_tick)
    {
        constexpr double kSpinMarginSec = 0.001;

        const int64_t spin_margin_ticks =
            static_cast<int64_t>(kSpinMarginSec / platform::SystemTime::GetTickDelta());

        if (deadline_tick - GetCurrentTick() > spin_margin_ticks)
            platform::SystemTime::SleepUntilTick(deadline_tick - spin_margin_ticks);

        while (GetCurrentTick() < deadline_tick)
        {
            CpuPause();
        }
    }
}
