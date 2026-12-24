#include "KitCook.h"
#include "KitManifest.h"
#include "MeshOptimizer.h"

#include <PhxEngine/Core/PhxDefines.h>

#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/Log.h>

#include <PhxCook/Importers/GltfKitImporter.h>

#include <atomic>
#include <cstring>

using namespace phx;
using namespace phx::cook;

namespace
{
    struct PlatformProfile
    {
        const char*     name;
        MeshletSettings meshlets;
    };

    // TODO: Data drive this via a TOML file eventually
    constexpr PlatformProfile kPlatformProfiles[] =
    {
        { "desktop", 
            { 
                .enabled        = true,
                .max_vertices   = 64,
                .max_triangles  = 124,
                .cone_weight    = 0.25f 
            } 
        },
    };

    const PlatformProfile* FindPlatformProfile(const char* name)
    {
        for (const PlatformProfile& profile : kPlatformProfiles)
        {
            if (std::strcmp(profile.name, name) == 0)
                return &profile;
        }
        return nullptr;
    }

    bool OptimizeMeshes(IntermediateKit& kit, const MeshletSettings& settings)
    {
        std::atomic_bool failed = false;

        // Dispatch keeps a reference to this, so it must outlive the Wait below.
        const auto optimize_mesh = [&](const Jobs::DispatchId& id)
        {
            IntermediateMesh& mesh = kit.meshes[id.global_index];
            OptimizeMesh(mesh);
            if (!BuildMeshlets(mesh, settings))
                failed = true;
        };

        Jobs::Barrier barrier;
        Jobs::Dispatch(optimize_mesh, static_cast<u32>(kit.meshes.size()), 1, barrier);
        Jobs::Wait(barrier);

        return !failed;
    }

    void LogMeshletStats(const IntermediateKit& kit)
    {
        size_t vertices = 0, triangles = 0, meshlets = 0;
        for (const IntermediateMesh& mesh : kit.meshes)
        {
            for (const IntermediateMesh::Primitive& prim : mesh.primitives)
            {
                vertices  += prim.positions.size();
                triangles += prim.indices.size() / 3;
                meshlets  += prim.meshlets.size();
            }
        }

        PHX_LOG_INFO(Log::Channels::App, "Optimized {0} meshes: {1} vertices, {2} triangles, {3} meshlets",
            kit.meshes.size(), vertices, triangles, meshlets);
    }
}

bool phx::cook::CookKit(const KitCookArgs& args)
{
    PHX_LOG_INFO(
        Log::Channels::App,
        "Cooking kit '{}' (manifest '{}') for '{}' -> '{}'",
        args.glb_path,
        args.manifest_path,
        args.platform,
        args.out_dir);

    const PlatformProfile* profile = FindPlatformProfile(args.platform);
    if (!profile)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Unknown platform '{}'", args.platform);
        return false;
    }

    KitManifest kit_manifest;
    if (!ParseKitManifest(args.manifest_path, kit_manifest))
        return false;

    PHX_LOG_INFO(Log::Channels::App, "Kit '{}': {} pieces in '{}'",
        kit_manifest.name, kit_manifest.pieces.size(), kit_manifest.glb);

    Result<IntermediateKit> result = GltfKitImporter::ImportKit(args.glb_path, kit_manifest);
    if (result.HasError())
    {
        PHX_LOG_ERROR(Log::Channels::App, "Failed to import kit '{0}'", kit_manifest.name);
        return false;
    }

    IntermediateKit& kit = result.GetValue();
    if (!OptimizeMeshes(kit, profile->meshlets))
        return false;

    LogMeshletStats(kit);

    // TODO: Cook one mesh asset per piece and one material asset per distinct material.
    // TODO: Write the kit table (piece name -> asset ID).

    PHX_LOG_ERROR(Log::Channels::App, "Kit cooking is not implemented yet");
    return false;
}
