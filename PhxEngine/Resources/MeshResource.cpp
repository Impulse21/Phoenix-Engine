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
}

namespace LoadHelpers
{
    static void OnHeaderLoaded(IO::Status status, const ResourceFileHeader& header);
}

void phx::resources::MeshResource::Dispose()
{
    // TODO: Disable for now put back after.
    PHX_ASSERT(false && "PUT BACK");
    // rhi::GpuFree(packed_mesh_buffer);
}

void phx::resources::MeshResource::StartLoad(MeshResource& resource, const char* virtual_path)
{
    // Resolve File path

    // Push to IO Queue.
#if false
    // -- Boiler plate code - maybe IO queue can handle this
    VFS::Location location;
    const bool resolved = phx::VFS::Resolve(virtual_path, location);
    if (!resolved)
    {
        PHX_LOG_ERROR(Log::Channels::Resources, "Failed to resolve file '{0}'", virtual_path);
        resource.state = Resource::State::Error;
        return;
    }

    PHX_ASSERT(
        location.kind != VFS::MountKind::Pak && 
        "Pak files are not supported yet - will need to resolve figure out how to handle in a clean way");

    // -- End of boilder plate code
#endif
    IO::FileHandle io_file_handle = IO::Open(virtual_path);
    if (!io_file_handle.IsValid())
    {
        PHX_LOG_ERROR(Log::Channels::Resources, "Failed to open handle to file '{0}'", virtual_path);
        resource.state = Resource::State::Error;
        return;
    }

    // -- Enqueue reads --
    // The issue here is we don't have a proper dest to store this data
    // that will out live this request.
    ResourceFileHeader file_header = {};
    IO::ReadRequest({
        .file = io_file_handle,
        .offset = 0,
        .size = sizeof(ResourceFileHeader),
        .dest = IO::MemoryDest{ .ptr = &file_header},
        .callback_fn = [file_header](IO::Status status) { 
                LoadHelpers::OnHeaderLoaded(status, file_header);
            }
    });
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


namespace LoadHelpers
{
    static void OnHeaderLoaded(IO::Status status, const ResourceFileHeader& header)
    {

    }
}
