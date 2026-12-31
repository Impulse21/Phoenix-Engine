#include "IOQueue.h"

#include <PhxEngine/Core/CVar.h>
#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/Pool.h>
#include <PhxEngine/Core/Profile.h>
#include <PhxEngine/Platform/IO.h>
#include <PhxEngine/Platform/Thread.h>
#include <PhxEngine/RHI/RHI.h>
#include <PhxEngine/RHI/GpuMemory/BumpAllocator.h>
#include <PhxEngine/VFS/VFS.h>

#include <algorithm>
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

    // Half of the staging buffer, and the copies reading from it. One batch fills
    // while the GPU works on the other.
    struct UploadBatch
    {
        struct Result
        {
            IO::IoCallbackFn callback;
            IO::Status       status;
        };

        rhi::GpuBumpAllocator staging;
        rhi::CommandBuffer    cmd    = {};     // Valid while recording
        rhi::UploadTicket     ticket = 0;      // Non-zero while the GPU has it
        std::vector<Result>   results;         // Dispatched when the GPU is done
    };

    // Only touched by the IO thread while it is running.
    UploadBatch g_batches[2];
    u32         g_filling_batch = 0;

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
static void ReadToGpu(const IO::File& file, const IO::FileRequest& request);
static rhi::GpuCpuRange<byte> AllocStaging(u64 size);
static void SubmitBatch();
static void FinishBatch(UploadBatch& batch);
static UploadBatch* GetBatchOnGpu();
static void DispatchCallback(const IO::IoCallbackFn& callback, IO::Status status);

void phx::IO::Initialize(IODesc&& io_desc)
{
    std::scoped_lock lock(g_mutex);
    PHX_ASSERT(!g_is_running);

    const u64 batch_size = (io_desc.staging_buffer.size / 2) & ~(rhi::GpuBumpAllocator::k_alignment - 1);
    for (u32 i = 0; i < 2; ++i)
    {
        g_batches[i] = {};
        if (batch_size > 0)
            g_batches[i].staging.Initialize(io_desc.staging_buffer.Slice(i * batch_size, batch_size));
    }
    g_filling_batch = 0;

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

    // The last callbacks. Not under the lock, they can call back into the queue.
    Jobs::Wait();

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

        // TOOD: DO I need special handling here for pak files
        // My idea was these are loaded at start, so loading them again seems odd, I would expect VFS to sort
        // of know how to get these. I guess IO nmeeds to do the same thing?
        PHX_ASSERT(
            location.kind != VFS::MountKind::Pak && 
            "Pak files are not supported yet - will need to resolve figure out how to handle in a clean way");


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
        // Nothing left to add to the batch, so don't hold it back.
        const auto has_uploads = [] { return g_batches[g_filling_batch].cmd.IsValid() || GetBatchOnGpu(); };

        entries.clear();
        {
            std::unique_lock lock(g_mutex);
            g_wake_signal.wait(lock, [&] { return !g_is_running || !g_incoming.empty() || has_uploads(); });

            // Nothing can be added once g_is_running is false, so the queue is drained.
            if (g_incoming.empty() && !has_uploads())
                return;

            std::swap(entries, g_incoming);
        }

        if (entries.empty())
        {
            // Finish one batch at a time, in case more requests have arrived meanwhile.
            SubmitBatch();
            FinishBatch(*GetBatchOnGpu());
            continue;
        }

        for (const QueueEntry& entry : entries)
        {
            if (entry.is_close)
                ProcessClose(entry.request.file);
            else
                ProcessRead(entry.request);

            // Don't leave finished uploads waiting behind a long queue of reads.
            UploadBatch* batch = GetBatchOnGpu();
            if (batch && rhi::IsTicketFinished(batch->ticket))
                FinishBatch(*batch);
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
        ReadToGpu(*file, request);
        return;     // Dispatches the callback itself.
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

void ReadToGpu(const IO::File& file, const IO::FileRequest& request)
{
    const auto* buffer  = std::get_if<IO::GpuBufferDest>(&request.dest);
    const auto* texture = std::get_if<IO::GpuTextureDest>(&request.dest);
    const u64 batch_size = g_batches[0].staging.Capacity();

    const char* error = nullptr;
    if (batch_size == 0)
        error = "GPU destinations need a staging buffer";
    else if (buffer && (!buffer->range.gpu || request.size > buffer->range.size))
        error = "it does not fit in the destination buffer";
    else if (texture && !texture->handle.IsValid())
        error = "the destination texture is invalid";
    else if (texture && request.size > batch_size)
        error = "the mip is larger than half of the staging buffer";

    if (error)
    {
        PHX_LOG_ERROR(k_log, "Can't read {} bytes of '{}': {}", request.size, file.path, error);
        DispatchCallback(request.callback_fn, IO::Status::Failed);
        return;
    }

    // A texture always fits in one piece, a buffer can take several batches.
    bool success = true;
    for (u64 done = 0; success && done < request.size;)
    {
        const u64 piece_size = std::min(request.size - done, batch_size);
        const rhi::GpuCpuRange<byte> staging = AllocStaging(piece_size);

        success = ReadToMemory(file, request.offset + done, piece_size, staging.cpu);
        if (success)
        {
            const rhi::CommandBuffer cmd = g_batches[g_filling_batch].cmd;
            if (texture)
                rhi::CmdCopyMemoryToTexture(cmd, { staging.gpu, piece_size }, texture->handle, texture->region);
            else
                rhi::CmdCopyMemory(cmd, { staging.gpu, piece_size }, { OffsetPointer(static_cast<byte*>(buffer->range.gpu), done), piece_size });
        }
        done += piece_size;
    }

    if (request.size == 0)
    {
        DispatchCallback(request.callback_fn, IO::Status::Success);
        return;
    }

    // Even a failure waits for the batch: earlier pieces may still be copying, and the
    // caller can free the destination as soon as the callback runs.
    g_batches[g_filling_batch].results.push_back({ request.callback_fn, success ? IO::Status::Success : IO::Status::Failed });
}

// Space in the filling batch, moving on to the other one if there isn't enough.
// `size` must fit in an empty batch. The batch is always recording afterwards.
rhi::GpuCpuRange<byte> AllocStaging(u64 size)
{
    rhi::GpuCpuRange<byte> range = {};
    if (g_batches[g_filling_batch].cmd.IsValid())
        range = g_batches[g_filling_batch].staging.Alloc(size);

    if (!range.IsValid())
    {
        SubmitBatch();

        UploadBatch& batch = g_batches[g_filling_batch];
        FinishBatch(batch);
        batch.cmd = rhi::BeginCommandRecording(rhi::CommandQueueType::Copy);
        range = batch.staging.Alloc(size);
    }

    PHX_ASSERT(range.IsValid());
    return range;
}

// Sends the filling batch to the GPU and starts filling the other. That one may still
// be on the GPU, so finish it before recording.
void SubmitBatch()
{
    UploadBatch& batch = g_batches[g_filling_batch];
    if (!batch.cmd.IsValid())
        return;

    batch.ticket = rhi::SubmitUpload(batch.cmd);
    batch.cmd = {};
    g_filling_batch ^= 1;
}

// Waits for the GPU if it still has the batch, then reports the results.
void FinishBatch(UploadBatch& batch)
{
    if (batch.ticket == 0)
        return;

    PHX_PROFILE_SCOPE_N("IO Finish Uploads");
    rhi::WaitForUpload(batch.ticket);

    for (const UploadBatch::Result& result : batch.results)
        DispatchCallback(result.callback, result.status);

    batch.results.clear();
    batch.staging.Reset();
    batch.ticket = 0;
}

// The oldest batch on the GPU, or null.
UploadBatch* GetBatchOnGpu()
{
    UploadBatch* oldest = nullptr;
    for (UploadBatch& batch : g_batches)
    {
        if (batch.ticket != 0 && (!oldest || batch.ticket < oldest->ticket))
            oldest = &batch;
    }
    return oldest;
}

// Never call this with g_mutex held: Jobs runs the callback right here if its queues are full.
void DispatchCallback(const IO::IoCallbackFn& callback, IO::Status status)
{
    Jobs::SubmitDetached([callback, status] { callback(status); }, Jobs::Priority::Low);
}
