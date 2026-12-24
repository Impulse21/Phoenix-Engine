#include "KitCook.h"
#include "Kitkit_manifest.h"

#include <PhxEngine/Core/PhxDefines.h>

#include <PhxEngine/Core/Log.h>
#include <PhxEngine/VFS/VFS.h>

#include <PhxCook/Importers/GltfKitImporter.h>


using namespace phx;
using namespace phx::cook;

// -- Foward declares ---
bool phx::cook::CookKit(const KitCookArgs& args)
{
    PHX_LOG_INFO(
        Log::Channels::App,
        "Cooking kit '{}' (manifest '{}') -> '{}'",
        args.glb_path,
        args.kit_manifest_path,
        args.out_dir);

    Kitkit_manifest kit_manifest;
    if (!ParseKitkit_manifest(args.kit_manifest_path, kit_manifest))
        return false;

    PHX_LOG_INFO(Log::Channels::App, "Kit '{}': {} pieces in '{}'",
        kit_manifest.name, kit_manifest.pieces.size(), kit_kit_manifest.glb);

    Result<IntermediateKit> result = GltfKitImporter::ImportKit(args.glb_path, kit_kit_manifest);
    if (result.HasError())
    {
        PHX_LOG_ERROR(Log::Channels::App, "Failed to import kit '{0}'", kit_kit_manifest.name);
        return false;
    }

    // TODO - Run Mesh through optimize for meshelets.
    // TODO: Cook one mesh asset per piece and one material asset per distinct material.
    // TODO: Write the kit table (piece name -> asset ID).

    PHX_LOG_ERROR(Log::Channels::App, "Kit cooking is not implemented yet");
    return false;
}
