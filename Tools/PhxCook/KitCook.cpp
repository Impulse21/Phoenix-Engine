#include "KitCook.h"
#include "KitManifest.h"

#include <unordered_map>
#include <PhxEngine/Core/PhxDefines.h>

#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/BitSet.h>

#include <PhxEngine/Filesystem/VFS.h>

#include "Importers/GltfKitImporter.h"
#include <cgltf.h>


using namespace phx;
using namespace phx::cook;

// -- Anon namespace ---
namespace
{
    struct CgltfScopeFree
    {
        cgltf_data* m_data;

        CgltfScopeFree(cgltf_data* data)
            : m_data(data)
        {
        }

        ~CgltfScopeFree()
        {
            if (m_data)
                cgltf_free(m_data);
        }
    }
}

// -- Foward declares ---
namespace phx::cook::details
{
    static bool ImportKit(const char* glb_path, const KitManifest& model);
    static bool ParseGltf(const MemoryBuffer& source, cgltf_data** out_data);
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

    ImportKit(args.glb_path, manifest);

    // TODO: Import the glb, one mesh per piece node. The node transform is ignored.
    // TODO: Cook one mesh asset per piece and one material asset per distinct material.
    // TODO: Write the kit table (piece name -> asset ID).

    PHX_LOG_ERROR(Log::Channels::App, "Kit cooking is not implemented yet");
    return false;
}

static bool details::ImportKit(const char* glb_path, const KitManifest& kit_manifest)
{
    if (!GltfKitImporter::ImportKit(glb_path, kit_manifest))
    {
        PHX_LOG_ERROR(Log::Channels::App, "Failed to import kit '{0}'", kit_manifest.name);
        return false;
    }


   if (!ParseGltf(source, &gltf_data))
    {
        PHX_LOG_ERROR(Log::Channels::App, "Could not parse glTF file '{0}'", glb_path);
        return false;
    }

    CgltfScopeFree scope_free(gltf_data);

    std::unordered_map<std::string, cgltf_mesh*> mesh_map;
    
    for (gltf_size i = 0; i < gltf_data->nodes_count; ++i)
    {
        cgltf_node& node = gltf_data->nodes[i];
        if (node.mesh && node.name != nullptr)
        {
            mesh_map[node.name] = node.mesh;
        }
    }

    std::vector<cgltf_mesh*> meshes;
    meshes.reserve(kit_manifest.pieces.size());

    bool missing_meshes = false;
    for (auto& piece : kit_manifest.pieces)
    {
        auto itr = mesh_map.find(piece.name);
        if (itr != mesh_map.end())
        {
            meshes.push_back(itr->second);
        }
        else
        {
            PHX_LOG_ERROR(Log::Channels::App, "Could not find mesh for piece '{0}'", piece.name);
            missing_meshes = false;
        }
    }

    if (missing_meshes)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Missing meshes for kit '{0}'", kit_manifest.name);
        return false;
    }

    BitSet ok = BitSet::Create((u32)meshes.size());

    Jobs::Barrier barrier;
    Jobs::Dispatch(
        [&](const Jobs::DispatchId& id)
        {
            ok[id.global_index] = ImportMeshes(*meshes[id.global_index], out[id.global_index]);
        },
        (u32)meshes.size(),
        1,
        barrier);

    Jobs::Wait(barrier);

    return true;
}
