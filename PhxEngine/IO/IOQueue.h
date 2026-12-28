#pragma once

#include <PhxEngine/Core/Handle.h>
#include <PhxEngine/Core/FixedCallable.h>

#include <PhxEngine/RHI/RHITypes.h>

#include <variant>

namespace phx::IO
{
    struct File;
    using FileHandle = Handle<File>;

    enum class Status
    {
        Success,
        Failed,
        Cancelled,
    };

    using IoCallbackFn = FixedCallable<32, void(Status)>;

    struct IODesc
    {
        phx::rhi::GpuCpuRange<void> staggingBuffer;
    };

    void Initialize(IODesc&& io_desc);
    void Shutdown();

    [[nodiscard]] FileHandle Open(const char* vitual_path);
    void Close(FileHandle file);
    u64 GetSize(FileHandle file);

    
    struct MemoryDest
    {
        void* ptr;
    };

    struct GpuBufferDest
    {
        rhi::GpuRange range;
    };

    struct GpuTextureDest
    {
        rhi::TextureHandle handle;
    };

    using Destination = std::variant<MemoryDest, GpuBufferDest, GpuTextureDest>;

    struct FileRequest
    {
        FileHandle file;
        u64 offset; // From Start of file
        u64 size;
        Destination dest;
        IoCallbackFn callback_fn;
    };

    void ReadRequest(FileRequest&& request);
}