#pragma once

#include <stdint.h>

namespace phx::platform::SystemTime
{
    void Initialize();

    int64_t GetCurrentTick();

    // Seconds per tick, valid after Initialize().
    double GetTickDelta();

    void SleepUntilTick(int64_t tick);
}
