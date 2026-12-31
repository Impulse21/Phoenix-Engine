#include "MeshResource.h"
#include "MeshFileFormat.h"

#include <PhxEngine/Core/Log.h>
#include <PhxEngine/RHI/RHI.h>
#include <PhxEngine/VFS/VFS.h>
#include <PhxEngine/IO/IOQueue.h>

#include <cstring>

using namespace phx;
using namespace phx::resources;

namespace
{
    constexpr Log::Channel k_log = { "MeshResource" };

    constexpr usize k_max_chunk_entries = 8;
    struct MeshLoadCtx
    {
        RefCountPtr<MeshResource> resource                          = nullptr;
        IO::FileHandle handle                                       = {};
        ResourceFileHeader header                                   = {};
        StaticArray<ChunkEntry, k_max_chunk_entries> chunk_entries  = {};
    };
}

// TODO: Move into it's on header/C++ file so it's easier to read
namespace LoadHelpers
{
    static void AdvanceLoad(MeshLoadCtx* mesh_load_ctx, IO::Status status = IO::Status::Success);
    static void FinishLoad(MeshLoadCtx* ctx, Resource::State state)
    {
        IO::Close(ctx->handle);
        ctx->resource->state = state;
        delete ctx;
    }

    static void FailLoad(MeshLoadCtx* ctx, const char* reason)
    {
        PHX_LOG_ERROR(k_log, "Failed to load mesh: {}", reason);
        FinishLoad(ctx, Resource::State::Error);
    }
}

void phx::resources::MeshResource::Dispose()
{
    // TODO: Disable for now put back after.
    PHX_ASSERT(false && "PUT BACK");
    // rhi::GpuFree(packed_mesh_buffer);
}

void phx::resources::MeshResource::StartLoad(RefCountPtr<MeshResource> resource, const char* virtual_path)
{
    IO::FileHandle io_file_handle = IO::Open(virtual_path);
    if (!io_file_handle.IsValid())
    {
        PHX_LOG_ERROR(Log::Channels::Resources, "Failed to open handle to file '{0}'", virtual_path);
        resource->state = Resource::State::Error;
        return;
    }

    MeshLoadCtx* ctx = new MeshLoadCtx();
    ctx->resource = resource;
    ctx->resource->state = State::Loading;

    LoadHelpers::AdvanceLoad(ctx);
}

RefCountPtr<MeshResource> phx::resources::CreateMeshResource(MemoryBuffer&& file_bytes)
{
    if (file_bytes.Size() < sizeof(ResourceFileHeader))
    {
        PHX_LOG_ERROR(k_log, "Mesh file too small to contain a header ({0} bytes)", file_bytes.Size());
        return nullptr;
    }

    const auto* header = reinterpret_cast<const ResourceFileHeader*>(file_bytes.Data());
    if (header->magic != kMeshFileMagic)
    {
        PHX_LOG_ERROR(k_log, "Mesh file has the wrong magic number");
        return nullptr;
    }

    if (header->version != kMeshFileVersion)
    {
        PHX_LOG_ERROR(k_log, "Mesh file version mismatch (file={0}, expected={1})", header->version, kMeshFileVersion);
        return nullptr;
    }

    const size_t chunk_table_offset = sizeof(ResourceFileHeader);
    const size_t chunk_table_bytes  = sizeof(ChunkEntry) * static_cast<size_t>(header->chunk_count);
    if (chunk_table_offset + chunk_table_bytes > file_bytes.Size())
    {
        PHX_LOG_ERROR(k_log, "Mesh file chunk table is out of bounds");
        return nullptr;
    }

    const auto* chunks = reinterpret_cast<const ChunkEntry*>(file_bytes.Data() + chunk_table_offset);

    const ChunkEntry* cpu_chunk = FindChunk(chunks, header->chunk_count, kMeshChunkType_Cpu);
    const ChunkEntry* gpu_chunk = FindChunk(chunks, header->chunk_count, kMeshChunkType_Geometry);
    if (!cpu_chunk || !gpu_chunk)
    {
        PHX_LOG_ERROR(k_log, "Mesh file is missing its CPU or geometry chunk");
        return nullptr;
    }

    if (static_cast<size_t>(cpu_chunk->offset) + cpu_chunk->size > file_bytes.Size() ||
        static_cast<size_t>(gpu_chunk->offset) + gpu_chunk->size > file_bytes.Size())
    {
        PHX_LOG_ERROR(k_log, "Mesh file chunk is out of bounds");
        return nullptr;
    }

    RefCountPtr<MeshResource> res = RefCountPtr<MeshResource>::Create();

    // TODO: Disable for now put back after.
    PHX_ASSERT(false && "PUT BACK");
    // res->packed_mesh_buffer = rhi::GpuMalloc(gpu_chunk->size, rhi::GpuMemoryUsage::Upload);
    // std::memcpy(res->packed_mesh_buffer.cpu_ptr, file_bytes.Data() + gpu_chunk->offset, gpu_chunk->size);

    const size_t cpu_chunk_offset = cpu_chunk->offset;
    res->cpu_data_buffer = std::move(file_bytes);
    res->cpu_data         = res->cpu_data_buffer.GetView<MeshResource::CpuData>(cpu_chunk_offset);

    res->state = Resource::State::Loaded;
    return res;
}

RefCountPtr<MeshResource> phx::resources::LoadMeshResource(const char* virtual_path)
{
    MemoryBuffer bytes = VFS::ReadFile(virtual_path);
    if (bytes.IsEmpty())
    {
        PHX_LOG_ERROR(k_log, "Failed to read mesh file '{0}'", virtual_path);
        return nullptr;
    }

    return CreateMeshResource(std::move(bytes));
}


// -- Resource Load Helpers impl ---
namespace LoadHelpers
{
    enum InternalState
	{
		State_Init						= Resource::State::Loading,
		State_Read_Header				= Resource::State::Loading + 1,
		State_Wait_Header				= Resource::State::Loading + 2,
		State_Parse_Metadata			= Resource::State::Loading + 3,
		State_Wait_Metadata				= Resource::State::Loading + 4,
		State_Load_Core_Data			= Resource::State::Loading + 5,
		State_Wait_Core_Data			= Resource::State::Loading + 6
	};

    static void AdvanceLoad( MeshLoadCtx* ctx, IO::Status status)
    {
        PHX_ASSERT(ctx);
        MeshResource* mesh_resource = ctx->resource.Get();

        if (status == IO::Status::Failed)
        {
            mesh_resource->state = Resource::State::Error;
        }

        switch (mesh_resource->state)
        {
        case InternalState::State_Init:
        {
            mesh_resource->state = State_Read_Header;
            IO::ReadRequest({
                .file = ctx->handle,
                .offset = 0,
                .size = sizeof(ResourceFileHeader),
                .dest = IO::MemoryDest{ .ptr = &ctx->header},
                .callback_fn = [ctx](IO::Status status) { 
                        LoadHelpers::AdvanceLoad(ctx, status);
                    }
            });
            break;
        }
        case State_Read_Header:
        {
            // TODO: ADd to common fucniotn
            const ResourceFileHeader& header = ctx->header;
            if (header.magic != kMeshFileMagic)
            {
                FailLoad(ctx, "Mesh file has the wrong magic number");
                break;
            }
            break;
        }
        case Resource::State::Error:
        {
            break;
        }

        case Resource::State::Unloaded:
        {
            break;
        }
        case Resource::State::Loaded:
        {
            FinishLoad(ctx, Resource::State::Loaded);
            // TODO: Clean up any data depending on state?
            IO::Close(ctx->handle);
            delete ctx;
        };
        }
    }
}
