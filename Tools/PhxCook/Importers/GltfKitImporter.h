#pragma once

#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/Result.h>

#include <PhxCook/Intermediate/IntermediateKit.h>
#include <PhxCook/KitManifest.h>

struct cgltf_data;

namespace phx::cook
{
    class GltfKitImporter
    {
    public:
        static Result<IntermediateKit> ImportKit(const char* glb_path, const KitManifest& kit_manifest);

    public:
        ~GltfKitImporter();
        
    private:
        GltfKitImporter(MemoryBuffer source, cgltf_data* gltf_data) noexcept;
        Result<IntermediateKit> Import(const KitManifest& kit_manifest);

    private:
        MemoryBuffer m_source;
        cgltf_data* m_gltf_data = nullptr;
    };
}