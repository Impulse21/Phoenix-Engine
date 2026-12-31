#pragma once

#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/RelativePtr.h>
#include <PhxEngine/Core/RefCountPtr.h>

#include <PhxEngine/RHI/RHITypes.h>

#include "Resource.h"

namespace phx::resources
{
    struct MeshResource : public Resource
    {
        PHX_DECLARE_RESOURCE(MeshResource)

        struct CpuData
        {
            // One per material. Byte offsets are into the geometry chunk.
            struct DrawInfo
            {
                u32 index_count;                // u32 indices
                u32 index_byte_offset;
                u32 stream_header_byte_offset;  // renderer::VertexStreamsHeader
                u32 material_dependency;        // Index into the dependencies chunk, or kInvalidDependency
            };

            // Mesh space, over all draws.
            float bounding_sphere[4];           // Centre, radius
            float bounds_min[3];
            float bounds_max[3];

            RelativePtr<DrawInfo> draw_info;
            u32 draw_info_count;
        };

        phx::MemoryBuffer cpu_data_buffer;
        TypedView<CpuData> cpu_data;

        rhi::GpuRange packed_mesh_buffer;

        void Dispose() override;

        static void StartLoad(RefCountPtr<MeshResource> resource, const char* virtual_path);
    };

    RefCountPtr<MeshResource> CreateMeshResource(MemoryBuffer&& file_bytes);
    RefCountPtr<MeshResource> LoadMeshResource(const char* virtual_path);
}
