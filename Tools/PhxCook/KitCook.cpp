#include "KitCook.h"
#include "KitManifest.h"

#include <PhxEngine/Core/Log.h>

using namespace phx;

bool phx::cook::CookKit(const KitCookArgs& args)
{
    PHX_LOG_INFO(Log::Channels::App, "Cooking kit '{}' (manifest '{}') -> '{}'",
        args.glb_path, args.manifest_path, args.out_dir);

    KitManifest manifest;
    if (!ParseKitManifest(args.manifest_path, manifest))
        return false;

    PHX_LOG_INFO(Log::Channels::App, "Kit '{}': {} pieces in '{}'",
        manifest.name, manifest.pieces.size(), manifest.glb);

    // TODO: Import the glb, one mesh per piece node. The node transform is ignored.
    // TODO: Cook one mesh asset per piece and one material asset per distinct material.
    // TODO: Write the kit table (piece name -> asset ID).

    PHX_LOG_ERROR(Log::Channels::App, "Kit cooking is not implemented yet");
    return false;
}
