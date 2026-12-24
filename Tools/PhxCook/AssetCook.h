#pragma once

#include <string>

namespace phx::cook
{
    struct IntermediateAssets;

    // Optimizes the meshes, then writes every mesh, texture and material to out_dir.
    // Kits and levels both cook through this. source_name is the kit or level name,
    // and starts every file name so that two sources never share a file. platform is
    // a profile name, see kPlatformProfiles in AssetCook.cpp. Errors are logged.
    bool CookAssets(IntermediateAssets& assets, const std::string& source_name, const char* platform, const char* out_dir);
}
