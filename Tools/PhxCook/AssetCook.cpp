#include <PhxCook/AssetCook.h>

#include <PhxEngine/Core/PhxDefines.h>

#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Resources/CookedPathBuilder.h>

#include <PhxCook/Intermediate/IntermediateAssets.h>
#include <PhxCook/MaterialCook.h>
#include <PhxCook/MeshCook.h>
#include <PhxCook/MeshOptimizer.h>
#include <PhxCook/TextureCook.h>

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

    bool CookMeshFile(IntermediateMesh& mesh, const std::string& source_name, u64 source_hash, const MeshletSettings& settings, const char* out_dir)
    {
        OptimizeMesh(mesh);
        if (!BuildMeshlets(mesh, settings))
            return false;

        const Result<MemoryBuffer> file = CookMesh(mesh, source_name, source_hash);
        if (file.HasError())
            return false;

        return WriteOsFile(ToOutputPath(out_dir, resources::CookedMeshPath(source_name, mesh.name)), file.GetValue());
    }

    bool CookMeshes(IntermediateAssets& assets, const std::string& source_name, const MeshletSettings& settings, const char* out_dir)
    {
        std::atomic_bool failed = false;

        // Dispatch keeps a reference to this, so it must outlive the Wait below.
        const auto cook_mesh = [&](const Jobs::DispatchId& id)
        {
            if (!CookMeshFile(assets.meshes[id.global_index], source_name, assets.source_hash, settings, out_dir))
                failed = true;
        };

        Jobs::Barrier barrier;
        Jobs::Dispatch(cook_mesh, static_cast<u32>(assets.meshes.size()), 1, barrier);
        Jobs::Wait(barrier);

        return !failed;
    }

    bool CookTextures(IntermediateAssets& assets, const std::string& source_name, const char* out_dir)
    {
        std::atomic_bool failed = false;

        // Dispatch keeps a reference to this, so it must outlive the Wait below.
        const auto cook_texture = [&](const Jobs::DispatchId& id)
        {
            const IntermediateTexture& texture = assets.textures[id.global_index];

            const Result<MemoryBuffer> file = CookTexture(texture, assets.source_hash);
            if (file.HasError() ||
                !WriteOsFile(ToOutputPath(out_dir, resources::CookedTexturePath(source_name, texture.name)), file.GetValue()))
            {
                failed = true;
            }
        };

        Jobs::Barrier barrier;
        Jobs::Dispatch(cook_texture, static_cast<u32>(assets.textures.size()), 1, barrier);
        Jobs::Wait(barrier);

        return !failed;
    }

    bool CookMaterials(const IntermediateAssets& assets, const std::string& source_name, const char* out_dir)
    {
        bool ok = true;
        for (const IntermediateMaterial& material : assets.materials)
        {
            const Result<MemoryBuffer> file = CookMaterial(material, assets, source_name);
            if (file.HasError() ||
                !WriteOsFile(ToOutputPath(out_dir, resources::CookedMaterialPath(source_name, material.name)), file.GetValue()))
            {
                ok = false;
            }
        }
        return ok;
    }

    void LogMeshletStats(const IntermediateAssets& assets)
    {
        size_t vertices = 0, triangles = 0, meshlets = 0;
        for (const IntermediateMesh& mesh : assets.meshes)
        {
            for (const IntermediateMesh::Primitive& prim : mesh.primitives)
            {
                vertices  += prim.positions.size();
                triangles += prim.indices.size() / 3;
                meshlets  += prim.meshlets.size();
            }
        }

        PHX_LOG_INFO(Log::Channels::App, "Cooked {0} meshes: {1} vertices, {2} triangles, {3} meshlets",
            assets.meshes.size(), vertices, triangles, meshlets);
    }
}

bool phx::cook::CookAssets(IntermediateAssets& assets, const std::string& source_name, const char* platform, const char* out_dir)
{
    const PlatformProfile* profile = FindPlatformProfile(platform);
    if (!profile)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Unknown platform '{}'", platform);
        return false;
    }

    if (!IsValidFileName(source_name) ||
        !CheckFileNames(assets.meshes) || !CheckFileNames(assets.textures) || !CheckFileNames(assets.materials))
    {
        return false;
    }

    if (!CookMeshes(assets, source_name, profile->meshlets, out_dir))
        return false;

    LogMeshletStats(assets);

    if (!CookTextures(assets, source_name, out_dir))
        return false;

    PHX_LOG_INFO(Log::Channels::App, "Cooked {0} textures", assets.textures.size());

    if (!CookMaterials(assets, source_name, out_dir))
        return false;

    PHX_LOG_INFO(Log::Channels::App, "Cooked {0} materials", assets.materials.size());
    return true;
}
