#pragma once

#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/Handle.h>
#include <PhxEngine/Core/FixedCallable.h>

#include <PhxEngine/RHI/RHITypes.h>

#include <variant>

// Asynchronous file reads. One IO thread works through requests in the order they
// were made, and reports each result by submitting the callback as a low priority job.
//
// Every function can be called from any thread, including from inside a callback,
// except Initialize and Shutdown.
//
// Optional: the app starts it, typically in OnInit after mounting, and must shut it
// down before freeing the staging buffer or anything a request writes to.
namespace phx::IO
{
    struct File;
    using FileHandle = Handle<File>;

    enum class Status
    {
        Success,
        Failed,
        Cancelled,  // The queue shut down first. Stop loading, don't retry.
    };

    // Runs exactly once per request, never inside the ReadRequest call. Don't assume
    // which thread it is on, and don't block in it waiting for another read.
    // Callbacks of different requests can overlap and finish in any order.
    using IoCallbackFn = FixedCallable<32, void(Status)>;

    struct IODesc
    {
        // CPU-visible memory GPU destinations are copied through, used only by the queue
        // until Shutdown. A texture mip can take at most half of it.
        // Leave empty to run without an RHI device, then only MemoryDest works.
        rhi::GpuCpuRange<byte> staging_buffer = {};
    };

    // Needs Jobs and VFS.
    void Initialize(IODesc&& io_desc);

    // Finishes the read and GPU copies in progress and cancels the rest. Waits for all jobs, so every
    // callback has run when this returns. Don't call it from a job.
    void Shutdown();

    // Mount everything before loading starts, the VFS mount table has no lock.
    // Returns an invalid handle on failure.
    [[nodiscard]] FileHandle Open(const char* virtual_path);

    // Takes its place in the queue: requests already made still complete, later ones fail.
    void Close(FileHandle file);

    // 0 for an invalid handle.
    [[nodiscard]] u64 GetSize(FileHandle file);

    struct MemoryDest
    {
        void* ptr = nullptr;
    };

    // GPU destinations report Success once the GPU has finished the copy, so the
    // callback can hand the data straight to a frame.
    struct GpuBufferDest
    {
        rhi::GpuRange range;
    };

    // One mip per request, tightly packed unless `region` says otherwise. It has to
    // fit in half of the staging buffer.
    struct GpuTextureDest
    {
        rhi::TextureHandle  handle;
        rhi::TexturCopyDesc region = {};
    };

    using Destination = std::variant<MemoryDest, GpuBufferDest, GpuTextureDest>;

    struct FileRequest
    {
        FileHandle   file;
        u64          offset = 0; // From the start of the file
        u64          size   = 0;
        Destination  dest;       // Must stay alive until the callback runs
        IoCallbackFn callback_fn;
    };

    void ReadRequest(FileRequest&& request);
}
