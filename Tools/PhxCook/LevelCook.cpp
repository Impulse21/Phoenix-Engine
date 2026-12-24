#include "LevelCook.h"
#include "AssetCook.h"
#include "LevelFile.h"

#include <PhxEngine/Core/Log.h>

#include <PhxCook/Importers/GltfImporter.h>

#include <algorithm>
#include <filesystem>
#include <string>

using namespace phx;
using namespace phx::cook;

namespace
{
    // Meshes that belong to this level only, such as the ground or terrain.
    bool CookLevelGeometry(const LevelFile& level, const LevelCookArgs& args)
    {
        const std::string glb_path = (std::filesystem::path(args.level_json_path).parent_path() / level.geometry).string();

        Result<IntermediateAssets> result = GltfImporter::ImportScene(glb_path.c_str());
        if (result.HasError())
        {
            PHX_LOG_ERROR(Log::Channels::App, "Failed to import the geometry of level '{0}'", level.name);
            return false;
        }

        IntermediateAssets& assets = result.GetValue();

        bool ok = true;
        for (const UniqueMeshDesc& mesh : level.unique_meshes)
        {
            const bool found = std::any_of(assets.nodes.begin(), assets.nodes.end(),
                [&](const IntermediateNode& node) { return node.name == mesh.name; });
            if (!found)
            {
                PHX_LOG_ERROR(Log::Channels::App, "Level '{0}': unique mesh '{1}' is not in '{2}'", level.name, mesh.name, glb_path);
                ok = false;
            }
        }

        return ok && CookAssets(assets, level.name, args.platform, args.out_dir);
    }
}

bool phx::cook::CookLevel(const LevelCookArgs& args)
{
    PHX_LOG_INFO(Log::Channels::App, "Cooking level '{}' for '{}' -> '{}'",
        args.level_json_path, args.platform, args.out_dir);

    LevelFile level;
    if (!ParseLevelFile(args.level_json_path, level))
        return false;

    size_t placement_count = 0;
    for (const StaticPieceGroup& group : level.static_pieces)
        placement_count += group.transforms.size();

    PHX_LOG_INFO(Log::Channels::App, "Level '{}': {} static pieces of {} kinds, {} entities, {} unique meshes",
        level.name, placement_count, level.static_pieces.size(), level.entities.size(), level.unique_meshes.size());

    if (!level.geometry.empty() && !CookLevelGeometry(level, args))
        return false;

    // TODO: Validate component fields against components.schema.json.
    // TODO: Resolve every piece name to a cooked mesh path, and report all names with no file at once.
    // TODO: Convert axes from Blender space to engine space, once.
    // TODO: Place the level geometry (IntermediateAssets::nodes) and tag shadow_only meshes.
    // TODO: Write the level file and the dependency list.

    PHX_LOG_ERROR(Log::Channels::App, "Writing the level file is not implemented yet");
    return false;
}
