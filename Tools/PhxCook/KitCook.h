#pragma once

namespace phx::cook
{
    // Inputs for one kit cook. All paths are as given on the command line;
    // the caller (PhxCook.cpp) has already checked they are non-empty.
    struct KitCookArgs
    {
        const char* glb_path;       // <name>.kit.glb from the exporter's kit mode
        const char* manifest_path;  // <name>.kit.manifest.json
        const char* out_dir;        // What the engine mounts at "resources://"
        const char* platform;       // Profile name, see kPlatformProfiles in AssetCook.cpp
    };

    // Returns false on any error. The error has already been logged,
    // naming the piece or file at fault.
    bool CookKit(const KitCookArgs& args);
}
