#include "IOQueue.h"

#include <PhxEngine/Core/Pool.h>
#include <PhxEngine/Platform/IO.h>

#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>

using namespace phx;

struct File
{
    platform::PlatformFileHandle platform_file_handle;
};

namespace
{
    std::atomic_bool g_is_running;
    std::thread g_io_thread;

    std::condition_variable g_wake_signal;

    phx::Pool<
}

// -- Private Forward Declares ---
namespace phx::IO
{
    static void MainThread();
}



void phx::IO::Initialize(IODesc&& io_desc)
{
    g_is_running = true;
    g_io_thread = std::thread(&MainThread);

    // TODO -- need to create a stagging GPU Allocation that is not
    // part of the Rebar for scratch buffer.
}

void phx::IO::Shutdown()
{
    if (g_is_running == false)
        return;

    g_is_running = false;
    g_wake_signal.notify_all();

    if (g_io_thread.joinable())
        g_io_thread.join();
}



// -- Private impl ---
static void IO::MainThread()
{
    std::vector<FileRequest> incoming;
    incoming.reserve(16);
    u64 loop_tick = 0;

    while(g_is_running)
    {

    }
}