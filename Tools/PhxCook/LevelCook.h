#pragma once

namespace phx::cook
{
    // Inputs for one level cook. All paths are as given on the command line;
    // the caller (PhxCook.cpp) has already checked they are non-empty.
    struct LevelCookArgs
    {
        const char* level_json_path;    // <name>.level.json. The geo glb and schema sit next to it.
        const char* kits_dir;           // Cooked/kits, holds the kit tables the level resolves against
        const char* out_dir;            // Cooked/levels
    };

    // Returns false on any error. The error has already been logged,
    // naming the entity or piece at fault.
    bool CookLevel(const LevelCookArgs& args);
}
