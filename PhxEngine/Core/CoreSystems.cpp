#include "CoreSystems.h"

#include <PhxEngine/Core/CVar.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/Thread.h>
#include <PhxEngine/Core/SystemTime.h>
#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Memory/Memory.h>
#include <PhxEngine/VFS/VFS.h>

using namespace phx;

void phx::CoreSystems::Initialize(Span<char*> args)
{
    CVar::Initialize(args);

    Log::Initialize();

    Thread::Initialize();
    SystemTime::Initialize();

    Memory::Initialize();
    Jobs::Initialize();

    VFS::Initialize();
}

void phx::CoreSystems::Shutdown()
{
    Jobs::Shutdown();
    VFS::Shutdown();
    Memory::Shutdown();

    Log::Shutdown();
    CVar::Shutdown();
}
