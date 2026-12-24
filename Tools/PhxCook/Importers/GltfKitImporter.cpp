#include <PhxCook/Importers/GltfKitImporter.h>

#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/VFS/VFS.h>

#include <cgltf.h>

#include <atomic>
#include <string>
#include <unordered_map>
#include <vector>

using namespace phx;
using namespace phx::cook;

namespace
{
    bool ImportMesh(const cgltf_mesh& mesh, IntermediateMesh& out_mesh)
    {
        (void)out_mesh;
        PHX_LOG_ERROR(Log::Channels::App, "Mesh import is not implemented yet ('{0}')", mesh.name ? mesh.name : "<unnamed>");
        return false;
    }

    bool DispatchImportMeshes(Span<cgltf_mesh*> meshes, IntermediateKit& kit)
    {
        std::atomic_bool import_failed = false;

        // Dispatch keeps a reference to this, so it must outlive the Wait below.
        const auto import_mesh = [&](const Jobs::DispatchId& id)
        {
            if (!ImportMesh(*meshes[id.global_index], kit.meshes[id.global_index]))
                import_failed = true;
        };

        Jobs::Barrier barrier;
        Jobs::Dispatch(import_mesh, (u32)meshes.size(), 1, barrier);
        Jobs::Wait(barrier);

        return !import_failed;
    }
}

Result<IntermediateKit> phx::cook::GltfKitImporter::ImportKit(const char* glb_path, const KitManifest& kit_manifest)
{
    MemoryBuffer source = VFS::ReadFile(glb_path);
    if (source.IsEmpty())
    {
        PHX_LOG_ERROR(Log::Channels::App, "Could not read glTF file '{0}'", glb_path);
        return Unexpected(ResultError::NotFound);
    }

    cgltf_options options = {
#if false
        .file = {
            .read = &CgltfReadFile,
            .release = &CgltfReleaseFile,
        }
#endif
    };

    cgltf_data*  gltf_data = nullptr;
    cgltf_result result    = cgltf_parse(&options, source.Data(), source.Size(), &gltf_data);
    if (result != cgltf_result_success)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Couldn't parse glTF file '{0}'", glb_path);
        return Unexpected(ResultError::Failure);
    }

    result = cgltf_load_buffers(&options, gltf_data, glb_path);
    if (result != cgltf_result_success)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Couldn't load glTF file '{0}'", glb_path);
        cgltf_free(gltf_data);
        return Unexpected(ResultError::Failure);
    }

    GltfKitImporter importer(std::move(source), gltf_data);
    return importer.Import(kit_manifest);
}

phx::cook::GltfKitImporter::GltfKitImporter(MemoryBuffer source, cgltf_data* gltf_data) noexcept
    : m_source(std::move(source))
    , m_gltf_data(gltf_data)
{
}

phx::cook::GltfKitImporter::~GltfKitImporter()
{
    if (m_gltf_data)
    {
        cgltf_free(m_gltf_data);
    }
}


Result<IntermediateKit> phx::cook::GltfKitImporter::Import(const KitManifest& kit_manifest)
{
    std::unordered_map<std::string, cgltf_mesh*> mesh_map;
    
    // -- Collect a map of meshes by node name for cross reference with manifest ---
    for (cgltf_size i = 0; i < m_gltf_data->nodes_count; ++i)
    {
        cgltf_node& node = m_gltf_data->nodes[i];
        if (node.mesh && node.name != nullptr)
        {
            mesh_map[node.name] = node.mesh;
        }
    }

    // -- Collect the cgltf meshes ---
    std::vector<cgltf_mesh*> meshes_to_inport;
    meshes_to_inport.reserve(kit_manifest.pieces.size());

    bool missing_meshes = false;
    for (auto& piece : kit_manifest.pieces)
    {
        auto itr = mesh_map.find(piece.name);
        if (itr != mesh_map.end())
        {
            meshes_to_inport.push_back(itr->second);
        }
        else
        {
            PHX_LOG_ERROR(Log::Channels::App, "Could not find mesh for piece '{0}'", piece.name.c_str());
            missing_meshes = true;
        }
    }

    if (missing_meshes)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Missing meshes for kit '{0}'", kit_manifest.name);
        return Unexpected(ResultError::Failure);
    }

    std::unordered_map<std::string, const cgltf_material*> used_material;
    for (const auto* mesh : meshes_to_inport)
    {
        for (cgltf_size i = 0; i < mesh->primitives_count; ++i)
        {
            const cgltf_primitive& prim = mesh->primitives[i];
            const cgltf_material* mtl = prim.material;
            if (!mtl)
                continue;

            const std::string mtl_name = mtl->name
                ? mtl->name
                : "Material_" + std::to_string(cgltf_material_index(m_gltf_data, mtl));
            used_material.try_emplace(mtl_name, mtl);
        }
    }
    // -- Import Kits ---
    IntermediateKit kit;
    kit.meshes.resize(meshes_to_inport.size());

    if (!DispatchImportMeshes(meshes_to_inport, kit))
        return Unexpected(ResultError::Failure);

    return kit;
}
