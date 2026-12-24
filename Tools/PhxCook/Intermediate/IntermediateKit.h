#pragma once

#include <PhxCook/Intermediate/IntermediateMesh.h>
#include <PhxCook/Intermediate/IntermediateTexture.h>
#include <PhxCook/Intermediate/IntermediateMaterials.h>

#include <vector>

namespace phx::cook
{
    struct IntermediateKit
    {
        std::vector<IntermediateMesh> meshes;
        std::vector<IntermediateTexture> textures;
        std::vector<IntermediateMaterial> materials;
    };
}