#pragma once

namespace phx::cook
{
    // Inputs for one level cook. All paths are as given on the command line;
    // the caller (PhxCook.cpp) has already checked they are non-empty.
    struct LevelCookArgs
    {
        const char* level_json_path;    // <name>.level.json. The geo glb and schema sit next to it.
        const char* out_dir;            // What the engine mounts at "resources://". Its kits are cooked here first.
        const char* platform;           // Profile name, see kPlatformProfiles in AssetCook.cpp
    };

    // Returns false on any error. The error has already been logged,
    // naming the entity or piece at fault.
    bool CookLevel(const LevelCookArgs& args);
}
