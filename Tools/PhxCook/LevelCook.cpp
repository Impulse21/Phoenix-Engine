#include "LevelCook.h"

#include <PhxEngine/Core/Log.h>

using namespace phx;

bool phx::cook::CookLevel(const LevelCookArgs& args)
{
    PHX_LOG_INFO(Log::Channels::App, "Cooking level '{}' (kits '{}') -> '{}'",
        args.level_json_path, args.kits_dir, args.out_dir);

    // TODO: Validate level.json (format, version) and components against components.schema.json.
    // TODO: Resolve every piece name through the kit tables, and report all unknown names at once.
    // TODO: Convert axes from Blender space to engine space, once.
    // TODO: Cook the geo glb meshes and tag shadow_only meshes.
    // TODO: Write the level file and the dependency list.

    PHX_LOG_ERROR(Log::Channels::App, "Level cooking is not implemented yet");
    return false;
}
