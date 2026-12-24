#pragma once

#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/RefCountPtr.h>
#include <PhxEngine/Core/RelativePtr.h>

#include <PhxEngine/Renderer/Shaders/PhxInterop.h>

#include "Resource.h"
#include "MaterialFileFormat.h"
#include "TextureResource.h"
#include "MeshResource.h"

#include <vector>

namespace phx::resources
{
    struct MaterialResource : public Resource
    {
        PHX_DECLARE_RESOURCE(MaterialResource)

        struct CpuData
        {
            u32 archetype_name_offset;      // In the strings chunk
            MaterialDomain domain;
            u32 double_sided;               // 0 or 1

            u32 param_count;
            RelativePtr<MaterialParam> params;
        };

        MemoryBuffer cpu_data_buffer;
        TypedView<CpuData> cpu_data;

        std::vector<RefCountPtr<TextureResource>> textures; // Keeps the ones gpu_data refers to alive
        renderer::MaterialData gpu_data;
    };

    RefCountPtr<MaterialResource> CreateMaterialResource(MemoryBuffer&& file_bytes);
    RefCountPtr<MaterialResource> LoadMaterialResource(const char* virtual_path);
    RefCountPtr<MaterialResource> LoadMaterialForDrawInfo(const MeshResource& mesh, const MeshResource::CpuData::DrawInfo& draw_info);
}
