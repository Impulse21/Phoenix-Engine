#pragma once

#include <PhxEngine/Core/MemoryBuffer.h>

#include "KitManifest.h"

class cgltf_data;

namespace phx::cook
{
    class GltfKitImporter
    {
    public:
        static bool ImportKit(const char* glb_path, const KitManifest& model);

    public:
        ~GltfKitImporter();
        
    private:
        GltfKitImporter(MemoryBuffer source, cgltf_data* gltf_data) noexcept;
        bool Import();

    private:
        MemoryBuffer m_source;
        cgltf_data* m_gltf_data = nullptr;
    };
}