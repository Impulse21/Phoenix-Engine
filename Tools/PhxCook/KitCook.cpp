#include "KitCook.h"
#include "KitManifest.h"

#include <unordered_map>
#include <PhxEngine/Core/PhxDefines.h>

#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/BitSet.h>

#include <PhxEngine/VFS/VFS.h>

#include <PhxCook/Importers/GltfKitImporter.h>
#include <cgltf.h>


using namespace phx;
using namespace phx::cook;

// -- Foward declares ---
namespace phx::cook::details
{
    static bool ImportKit(const char* glb_path, const KitManifest& model);
}

bool phx::cook::CookKit(const KitCookArgs& args)
{
    PHX_LOG_INFO(
        Log::Channels::App,
        "Cooking kit '{}' (manifest '{}') -> '{}'",
        args.glb_path,
        args.manifest_path,
        args.out_dir);

    KitManifest manifest;
    if (!ParseKitManifest(args.manifest_path, manifest))
        return false;

    PHX_LOG_INFO(Log::Channels::App, "Kit '{}': {} pieces in '{}'",
        manifest.name, manifest.pieces.size(), manifest.glb);

    if (!details::ImportKit(args.glb_path, manifest))
        return false;

    // TODO: Import the glb, one mesh per piece node. The node transform is ignored.
    // TODO: Cook one mesh asset per piece and one material asset per distinct material.
    // TODO: Write the kit table (piece name -> asset ID).

    PHX_LOG_ERROR(Log::Channels::App, "Kit cooking is not implemented yet");
    return false;
}

static bool details::ImportKit(const char* glb_path, const KitManifest& kit_manifest)
{
    Result<IntermediateKit> result = GltfKitImporter::ImportKit(glb_path, kit_manifest);
    if (result.HasError())
    {
        PHX_LOG_ERROR(Log::Channels::App, "Failed to import kit '{0}'", kit_manifest.name);
        return false;
    }
    return true;
}
