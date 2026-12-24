#include "KitCook.h"
#include "KitManifest.h"
#include "MaterialCook.h"
#include "MeshCook.h"
#include "MeshOptimizer.h"
#include "TextureCook.h"

#include <PhxEngine/Core/PhxDefines.h>

#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Resources/CookedPathBuilder.h>

#include <PhxCook/Importers/GltfKitImporter.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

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

    // Cooked files refer to each other by "resources://" path. The output
    // directory is what the engine mounts there.
    std::string ToOutputPath(const char* out_dir, const std::string& virtual_path)
    {
        constexpr std::string_view kScheme = "resources://";
        PHX_ASSERT(virtual_path.starts_with(kScheme));
        return std::string(out_dir) + "/" + virtual_path.substr(kScheme.size());
    }

    bool WriteOsFile(const std::string& path, const MemoryBuffer& data)
    {
        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(data.Data()), static_cast<std::streamsize>(data.Size()));
        file.close();
        if (!file)
        {
            PHX_LOG_ERROR(Log::Channels::App, "Could not write '{0}'", path);
            return false;
        }
        return true;
    }

    // Asset names become file names.
    bool IsValidFileName(const std::string& name)
    {
        if (!name.empty() && name.find_first_of("/\\:*?\"<>|") == std::string::npos)
            return true;

        PHX_LOG_ERROR(Log::Channels::App, "'{0}' cannot be used as a file name", name);
        return false;
    }

    // Assets cook in parallel, so two of one type must never share a file name.
    // Compared without case, because Windows file names ignore it.
    template <typename TAsset>
    bool CheckFileNames(const std::vector<TAsset>& assets)
    {
        bool ok = true;
        std::unordered_set<std::string> seen;
        for (const TAsset& asset : assets)
        {
            if (!IsValidFileName(asset.name))
            {
                ok = false;
                continue;
            }

            std::string key = asset.name;
            std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (!seen.insert(std::move(key)).second)
            {
                PHX_LOG_ERROR(Log::Channels::App, "Two assets of the same type are named '{0}' (ignoring case)", asset.name);
                ok = false;
            }
        }
        return ok;
    }

    bool CookKitMesh(IntermediateMesh& mesh, const std::string& kit_name, u64 source_hash, const MeshletSettings& settings, const char* out_dir)
    {
        OptimizeMesh(mesh);
        if (!BuildMeshlets(mesh, settings))
            return false;

        const Result<MemoryBuffer> file = CookMesh(mesh, kit_name, source_hash);
        if (file.HasError())
            return false;

        return WriteOsFile(ToOutputPath(out_dir, resources::CookedMeshPath(kit_name, mesh.name)), file.GetValue());
    }

    bool CookKitMeshes(IntermediateKit& kit, const std::string& kit_name, const MeshletSettings& settings, const char* out_dir)
    {
        std::atomic_bool failed = false;

        // Dispatch keeps a reference to this, so it must outlive the Wait below.
        const auto cook_mesh = [&](const Jobs::DispatchId& id)
        {
            if (!CookKitMesh(kit.meshes[id.global_index], kit_name, kit.source_hash, settings, out_dir))
                failed = true;
        };

        Jobs::Barrier barrier;
        Jobs::Dispatch(cook_mesh, static_cast<u32>(kit.meshes.size()), 1, barrier);
        Jobs::Wait(barrier);

        return !failed;
    }

    bool CookKitTextures(IntermediateKit& kit, const std::string& kit_name, const char* out_dir)
    {
        std::atomic_bool failed = false;

        // Dispatch keeps a reference to this, so it must outlive the Wait below.
        const auto cook_texture = [&](const Jobs::DispatchId& id)
        {
            const IntermediateTexture& texture = kit.textures[id.global_index];

            const Result<MemoryBuffer> file = CookTexture(texture, kit.source_hash);
            if (file.HasError() ||
                !WriteOsFile(ToOutputPath(out_dir, resources::CookedTexturePath(kit_name, texture.name)), file.GetValue()))
            {
                failed = true;
            }
        };

        Jobs::Barrier barrier;
        Jobs::Dispatch(cook_texture, static_cast<u32>(kit.textures.size()), 1, barrier);
        Jobs::Wait(barrier);

        return !failed;
    }

    bool CookKitMaterials(const IntermediateKit& kit, const std::string& kit_name, const char* out_dir)
    {
        bool ok = true;
        for (const IntermediateMaterial& material : kit.materials)
        {
            const Result<MemoryBuffer> file = CookMaterial(material, kit, kit_name);
            if (file.HasError() ||
                !WriteOsFile(ToOutputPath(out_dir, resources::CookedMaterialPath(kit_name, material.name)), file.GetValue()))
            {
                ok = false;
            }
        }
        return ok;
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

        PHX_LOG_INFO(Log::Channels::App, "Cooked {0} meshes: {1} vertices, {2} triangles, {3} meshlets",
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
    if (!IsValidFileName(kit_manifest.name) ||
        !CheckFileNames(kit.meshes) || !CheckFileNames(kit.textures) || !CheckFileNames(kit.materials))
    {
        return false;
    }

    if (!CookKitMeshes(kit, kit_manifest.name, profile->meshlets, args.out_dir))
        return false;

    LogMeshletStats(kit);

    if (!CookKitTextures(kit, kit_manifest.name, args.out_dir))
        return false;

    PHX_LOG_INFO(Log::Channels::App, "Cooked {0} textures", kit.textures.size());

    if (!CookKitMaterials(kit, kit_manifest.name, args.out_dir))
        return false;

    PHX_LOG_INFO(Log::Channels::App, "Cooked {0} materials", kit.materials.size());

    // TODO: Write the kit table (piece name -> asset ID).

    PHX_LOG_ERROR(Log::Channels::App, "Kit table cooking is not implemented yet");
    return false;
}
