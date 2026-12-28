#include "IOQueue.h"

#include <PhxEngine/Core/CVar.h>
#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/Pool.h>
#include <PhxEngine/Core/Profile.h>
#include <PhxEngine/Platform/IO.h>
#include <PhxEngine/Platform/Thread.h>
#include <PhxEngine/VFS/VFS.h>

#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

using namespace phx;

PHX_CVAR_INT(io_max_open_files, 256, "Maximum files the IO queue can have open at once");

namespace phx::IO
{
    struct File
    {
        platform::PlatformFileHandle os_handle   = {};
        u64                          base_offset = 0;   // Non-zero for pak entries
        u64                          size        = 0;
        char                         path[VFS::k_max_path] = {};   // For error messages
    };

    // Pool can destroy an entry twice.
    static_assert(std::is_trivially_destructible_v<File>);
}

namespace
{
    constexpr Log::Channel k_log = { "IO" };

    struct QueueEntry
    {
        IO::FileRequest request  = {};
        bool            is_close = false;   // Only request.file is used
    };

    std::thread             g_io_thread;
    std::condition_variable g_wake_signal;

    // Guards everything below.
    std::mutex                  g_mutex;
    bool                        g_is_running      = false;
    u32                         g_open_file_count = 0;
    std::vector<QueueEntry>     g_incoming;
    Pool<IO::File, IO::File>    g_files;
}

// -- Private Forward Declares ---
static void IoThreadMain();
static void ProcessRead(const IO::FileRequest& request);
static void ProcessClose(IO::FileHandle handle);
static bool ReadToMemory(const IO::File& file, u64 offset, u64 size, void* dest);
static void DispatchCallback(const IO::IoCallbackFn& callback, IO::Status status);

void phx::IO::Initialize([[maybe_unused]] IODesc&& io_desc)
{
    std::scoped_lock lock(g_mutex);
    PHX_ASSERT(!g_is_running);

    // TODO: GPU destinations will stage through io_desc.staging_buffer.

    g_files.Initialize(static_cast<u32>(CVar_io_max_open_files.Get()));
    g_open_file_count = 0;
    g_is_running = true;

    g_io_thread = std::thread(&IoThreadMain);
    platform::Thread::SetThreadName(g_io_thread, "IO Queue");
}

void phx::IO::Shutdown()
{
    {
        std::scoped_lock lock(g_mutex);
        if (!g_is_running)
            return;

        g_is_running = false;
    }

    g_wake_signal.notify_all();
    g_io_thread.join();

    std::scoped_lock lock(g_mutex);
    if (g_open_file_count > 0)
        PHX_LOG_WARN(k_log, "{} files were still open at shutdown", g_open_file_count);

    g_files.ForEach([](File& file) { platform::CloseFile(file.os_handle); });
    g_files.Shutdown();
    g_open_file_count = 0;
}

IO::FileHandle phx::IO::Open(const char* virtual_path)
{
    PHX_PROFILE_SCOPE_N("IO Open");

    VFS::Location location;
    if (!VFS::Resolve(virtual_path, location))
    {
        PHX_LOG_ERROR(k_log, "Failed to find '{}'", virtual_path);
        return {};
    }

    if (location.compression != VFS::Compression::None)
    {
        PHX_LOG_ERROR(k_log, "'{}' is compressed, which is not supported yet", virtual_path);
        return {};
    }

    Result<platform::PlatformFileHandle> os_handle =
        platform::OpenFile(location.os_path, platform::FileMode::Read | platform::FileMode::Binary);
    if (!os_handle)
    {
        PHX_LOG_ERROR(k_log, "Failed to open '{}'", virtual_path);
        return {};
    }

    {
        std::scoped_lock lock(g_mutex);
        if (g_is_running && g_open_file_count < static_cast<u32>(CVar_io_max_open_files.Get()))
        {
            FileHandle handle = g_files.Allocate();
            g_open_file_count++;

            File* file = g_files.Get(handle);
            file->os_handle   = *os_handle;
            file->base_offset = location.offset;
            file->size        = location.size;
            std::snprintf(file->path, sizeof(file->path), "%s", virtual_path);
            return handle;
        }
    }

    platform::CloseFile(*os_handle);
    PHX_LOG_ERROR(k_log, "Can't open '{}': too many open files, or the queue is not running", virtual_path);
    return {};
}

void phx::IO::Close(FileHandle file)
{
    {
        std::scoped_lock lock(g_mutex);
        if (!g_is_running)
            return;     // Shutdown closes every file.

        g_incoming.push_back({ .request = { .file = file }, .is_close = true });
    }

    g_wake_signal.notify_one();
}

u64 phx::IO::GetSize(FileHandle handle)
{
    std::scoped_lock lock(g_mutex);
    if (!g_is_running)
        return 0;

    const File* file = g_files.Get(handle);
    return file ? file->size : 0;
}

void phx::IO::ReadRequest(FileRequest&& request)
{
    PHX_ASSERT(request.callback_fn.IsValid());

    bool is_queued = false;
    {
        std::scoped_lock lock(g_mutex);
        if (g_is_running)
        {
            g_incoming.push_back({ .request = std::move(request) });
            is_queued = true;
        }
    }

    if (is_queued)
        g_wake_signal.notify_one();
    else
        DispatchCallback(request.callback_fn, Status::Cancelled);
}

// -- Private impl ---
void IoThreadMain()
{
#if defined(PHX_PROFILING_ENABLED)
    tracy::SetThreadName("IO Queue");
#endif

    std::vector<QueueEntry> entries;
    while (true)
    {
        entries.clear();
        {
            std::unique_lock lock(g_mutex);
            g_wake_signal.wait(lock, [] { return !g_is_running || !g_incoming.empty(); });

            // Nothing can be added once g_is_running is false, so the queue is drained.
            if (g_incoming.empty())
                return;

            std::swap(entries, g_incoming);
        }

        for (const QueueEntry& entry : entries)
        {
            if (entry.is_close)
                ProcessClose(entry.request.file);
            else
                ProcessRead(entry.request);
        }
    }
}

void ProcessRead(const IO::FileRequest& request)
{
    PHX_PROFILE_SCOPE_N("IO Read");

    // Safe to use after unlocking: only this thread closes files while it is running.
    const IO::File* file = nullptr;
    bool is_cancelled = false;
    {
        std::scoped_lock lock(g_mutex);
        is_cancelled = !g_is_running;
        file = g_files.Get(request.file);
    }

    if (is_cancelled)
    {
        DispatchCallback(request.callback_fn, IO::Status::Cancelled);
        return;
    }

    bool success = false;
    if (!file)
    {
        PHX_LOG_ERROR(k_log, "Read from a file that is not open");
    }
    else if (request.offset > file->size || request.size > file->size - request.offset)
    {
        PHX_LOG_ERROR(k_log, "Read of {} bytes at {} is outside '{}' ({} bytes)",
            request.size, request.offset, file->path, file->size);
    }
    else if (const auto* memory = std::get_if<IO::MemoryDest>(&request.dest))
    {
        success = ReadToMemory(*file, request.offset, request.size, memory->ptr);
    }
    else
    {
        // TODO: read into the staging buffer, then copy on the GPU.
        PHX_LOG_ERROR(k_log, "Can't read '{}': GPU destinations are not supported yet", file->path);
    }

    DispatchCallback(request.callback_fn, success ? IO::Status::Success : IO::Status::Failed);
}

void ProcessClose(IO::FileHandle handle)
{
    platform::PlatformFileHandle os_handle = {};
    {
        std::scoped_lock lock(g_mutex);
        const IO::File* file = g_files.Get(handle);
        if (!file)
            return;

        os_handle = file->os_handle;
        g_files.Free(handle);
        g_open_file_count--;
    }

    platform::CloseFile(os_handle);
}

bool ReadToMemory(const IO::File& file, u64 offset, u64 size, void* dest)
{
    if (size == 0)
        return true;

    if (!platform::SeekFile(file.os_handle, static_cast<i64>(file.base_offset + offset), platform::FileSeekOrigin::Begin))
    {
        PHX_LOG_ERROR(k_log, "Failed to seek to {} in '{}'", offset, file.path);
        return false;
    }

    const usize bytes_read = platform::ReadFile(file.os_handle, dest, size);
    if (bytes_read != size)
    {
        PHX_LOG_ERROR(k_log, "Short read on '{}': got {} of {} bytes", file.path, bytes_read, size);
        return false;
    }

    return true;
}

// Never call this with g_mutex held: Jobs runs the callback right here if its queues are full.
void DispatchCallback(const IO::IoCallbackFn& callback, IO::Status status)
{
    Jobs::SubmitDetached([callback, status] { callback(status); }, Jobs::Priority::Low);
}
