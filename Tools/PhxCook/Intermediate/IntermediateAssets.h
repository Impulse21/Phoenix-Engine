#pragma once

#include <PhxCook/Intermediate/IntermediateMesh.h>
#include <PhxCook/Intermediate/IntermediateTexture.h>
#include <PhxCook/Intermediate/IntermediateMaterials.h>

#include <string>
#include <vector>

namespace phx::cook
{
    // One placement of a mesh.
    struct IntermediateNode
    {
        std::string name;
        u32         mesh_index = 0;             // Into IntermediateAssets::meshes
        float       world_transform[16] = {};   // Column major, in glTF space (Y up)
    };

    // Everything imported from one glTF file.
    struct IntermediateAssets
    {
        u64 source_hash = 0; // Hash of the glb

        std::vector<IntermediateMesh> meshes;
        std::vector<IntermediateTexture> textures;
        std::vector<IntermediateMaterial> materials;
        std::vector<IntermediateNode> nodes; // Only filled by GltfImporter::ImportScene
    };
}