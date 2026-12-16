#pragma once

#include <PhxEngine/Core/Span.h>

namespace phx
{
    // Bring-up and teardown of the engine's core subsystems: everything that does
    // not need a window or the RHI. Runtime and offline tools (PhxCook) both call
    // this pair, so the start-up order lives in one place.
    namespace CoreSystems
    {
        void Initialize(Span<char*> args);

        void Shutdown();
    }
}
