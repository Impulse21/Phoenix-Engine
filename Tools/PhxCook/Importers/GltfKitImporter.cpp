#include "GltfKitImporter.h"

#include "cgif.h"

using namespace phx;
using namespace phx::cook;

bool phx::cook::GltfKitImporter::ImportKit(const char* glb_path, const KitManifest& model)
{
    MemoryBuffer source = VFS::ReadFile(glb_path);
    if (source.IsEmpty())
    {
        PHX_LOG_ERROR(Log::Channels::App, "Could not read glTF file '{0}'", glb_path);
        return false;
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
        return false;
    }

    result = cgltf_load_buffers(&options, gltf_data, glb_path);
    if (result != cgltf_result_success)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Couldn't load glTF file '{0}'", glb_path);
        cgltf_free(gltf_data);
        return false;
    }

    GltfKitImporter importer(std::move(source), gltf_data);
    return importer.Import();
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


bool phx::cook::GltfKitImporter::Import()
{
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
    return false;
}
