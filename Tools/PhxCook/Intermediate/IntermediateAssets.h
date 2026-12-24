#pragma once

#include <PhxCook/Intermediate/IntermediateMesh.h>
#include <PhxCook/Intermediate/IntermediateTexture.h>
#include <PhxCook/Intermediate/IntermediateMaterials.h>

#include <vector>

namespace phx::cook
{
    struct IntermediateKit
    {
        u64 source_hash = 0; // Hash of the glb

        std::vector<IntermediateMesh> meshes;
        std::vector<IntermediateTexture> textures;
        std::vector<IntermediateMaterial> materials;
    };
}