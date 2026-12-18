#include "LevelCook.h"
#include "LevelFile.h"

#include <PhxEngine/Core/Log.h>

using namespace phx;

bool phx::cook::CookLevel(const LevelCookArgs& args)
{
    PHX_LOG_INFO(Log::Channels::App, "Cooking level '{}' (kits '{}') -> '{}'",
        args.level_json_path, args.kits_dir, args.out_dir);

    LevelFile level;
    if (!ParseLevelFile(args.level_json_path, level))
        return false;

    size_t placement_count = 0;
    for (const StaticPieceGroup& group : level.static_pieces)
        placement_count += group.transforms.size();

    PHX_LOG_INFO(Log::Channels::App, "Level '{}': {} static pieces of {} kinds, {} entities, {} unique meshes",
        level.name, placement_count, level.static_pieces.size(), level.entities.size(), level.unique_meshes.size());

    // TODO: Validate component fields against components.schema.json.
    // TODO: Resolve every piece name through the kit tables, and report all unknown names at once.
    // TODO: Convert axes from Blender space to engine space, once.
    // TODO: Cook the geo glb meshes and tag shadow_only meshes.
    // TODO: Write the level file and the dependency list.

    PHX_LOG_ERROR(Log::Channels::App, "Level cooking is not implemented yet");
    return false;
}
