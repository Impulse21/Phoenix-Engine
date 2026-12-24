#pragma once

#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/Result.h>

#include <PhxCook/Intermediate/IntermediateAssets.h>

#include <string>
#include <vector>

struct cgltf_data;
struct cgltf_mesh;

namespace phx::cook
{
    class GltfImporter
    {
    public:
        // Imports the meshes of the named nodes, in the order given. A name that is
        // not in the file is an error. Where the nodes are placed is ignored.
        static Result<IntermediateAssets> ImportMeshes(const char* glb_path, const std::vector<std::string>& node_names);

        // Imports every mesh a node uses, and where each node is placed. Nodes that
        // share a mesh share one IntermediateMesh, named after the first of them.
        static Result<IntermediateAssets> ImportScene(const char* glb_path);

    public:
        GltfImporter(const GltfImporter&) = delete;
        GltfImporter& operator=(const GltfImporter&) = delete;
        ~GltfImporter();

    private:
        GltfImporter() = default;

        struct MeshSource
        {
            std::string       name;
            const cgltf_mesh* mesh;
        };

        bool Open(const char* glb_path);
        Result<IntermediateAssets> Import(const std::vector<MeshSource>& mesh_sources);

    private:
        const char*  m_path = "";
        MemoryBuffer m_source;
        cgltf_data*  m_gltf_data = nullptr;
    };
}
