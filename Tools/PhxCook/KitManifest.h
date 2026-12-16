#pragma once

#include <PhxEngine/Core/PhxDefines.h>

#include <string>
#include <vector>

namespace phx::cook
{
    inline constexpr u32 kKitManifestVersion = 1;

    struct KitPiece
    {
        std::string              name;              
        float                    bbox_min[3] = {};
        float                    bbox_max[3] = {};
        u32                      tris        = 0;
        std::vector<std::string> materials;
    };

    struct KitManifest
    {
        std::string           name;
        std::string           glb;
        std::vector<KitPiece> pieces;
    };

    bool ParseKitManifest(const char* path, KitManifest& out);
}
