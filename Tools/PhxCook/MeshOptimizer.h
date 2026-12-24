#pragma once

#include <PhxEngine/Core/PhxDefines.h>

namespace phx::cook
{
    struct IntermediateMesh;

    struct MeshletSettings
    {
        bool  enabled       = true;
        u32   max_vertices  = 64;    // 3 to 256
        u32   max_triangles = 124;   // 1 to 512
        float cone_weight   = 0.25f; // 0 to 1. Higher gives tighter normal cones but looser bounds
    };

    void OptimizeMesh(IntermediateMesh& mesh);

    // Fills the meshlet arrays of every primitive. Run after OptimizeMesh:
    // meshlets refer to vertices by index, so reordering them later breaks this.
    // Returns false, with the error logged, if the settings are out of range.
    bool BuildMeshlets(IntermediateMesh& mesh, const MeshletSettings& settings);
}
