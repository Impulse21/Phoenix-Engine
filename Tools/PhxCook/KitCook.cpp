#include "KitCook.h"
#include "AssetCook.h"
#include "KitManifest.h"

#include <PhxEngine/Core/Log.h>

#include <PhxCook/Importers/GltfImporter.h>

#include <string>
#include <vector>

using namespace phx;
using namespace phx::cook;

bool phx::cook::CookKit(const KitCookArgs& args)
{
    PHX_LOG_INFO(
        Log::Channels::App,
        "Cooking kit '{}' (manifest '{}') for '{}' -> '{}'",
        args.glb_path,
        args.manifest_path,
        args.platform,
        args.out_dir);

    KitManifest kit_manifest;
    if (!ParseKitManifest(args.manifest_path, kit_manifest))
        return false;

    PHX_LOG_INFO(Log::Channels::App, "Kit '{}': {} pieces in '{}'",
        kit_manifest.name, kit_manifest.pieces.size(), kit_manifest.glb);

    // The piece name is the permanent ID, not the glTF mesh name.
    std::vector<std::string> piece_names;
    piece_names.reserve(kit_manifest.pieces.size());
    for (const KitPiece& piece : kit_manifest.pieces)
        piece_names.push_back(piece.name);

    Result<IntermediateAssets> assets = GltfImporter::ImportMeshes(args.glb_path, piece_names);
    if (assets.HasError())
    {
        PHX_LOG_ERROR(Log::Channels::App, "Failed to import kit '{0}'", kit_manifest.name);
        return false;
    }

    return CookAssets(assets.GetValue(), kit_manifest.name, args.platform, args.out_dir);
}
