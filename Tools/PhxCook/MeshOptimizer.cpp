#include <PhxCook/MeshOptimizer.h>

#include <PhxEngine/Core/Log.h>

#include <PhxCook/Intermediate/IntermediateMesh.h>

#include <meshoptimizer.h>

#include <algorithm>
#include <vector>

using namespace phx;
using namespace phx::cook;

namespace
{
    // hlslpp stores every vector in a 16 byte register, so this is the stride of
    // each stream. Only the first component_count floats hold vertex data.
    constexpr size_t kVectorStride = sizeof(float) * 4;

    // Calls fn(stream, component_count) for each vertex stream the primitive has.
    template <typename TFn>
    void ForEachStream(IntermediateMesh::Primitive& prim, const TFn& fn)
    {
        const auto visit = [&](auto& stream, size_t component_count)
        {
            static_assert(sizeof(stream[0]) == kVectorStride);
            if (!stream.empty())
                fn(stream, component_count);
        };

        visit(prim.positions,   3);
        visit(prim.normals,     3);
        visit(prim.texCoords_0, 2);
        visit(prim.texCoords_1, 2);
        visit(prim.tangents,    4);
        visit(prim.colour,      3);
        visit(prim.joints_0,    4);
        visit(prim.weights_0,   4);
    }

    void RemapPrimitive(IntermediateMesh::Primitive& prim, const std::vector<u32>& remap, size_t new_vertex_count)
    {
        const size_t old_vertex_count = remap.size();

        ForEachStream(prim, [&](auto& stream, size_t)
        {
            meshopt_remapVertexBuffer(stream.data(), stream.data(), old_vertex_count, kVectorStride, remap.data());
            stream.resize(new_vertex_count);
        });

        meshopt_remapIndexBuffer(prim.indices.data(), prim.indices.data(), prim.indices.size(), remap.data());
    }

    void OptimizePrimitive(IntermediateMesh::Primitive& prim)
    {
        // -- Merge vertices that match in every stream ---
        std::vector<meshopt_Stream> streams;
        ForEachStream(prim, [&](auto& stream, size_t component_count)
        {
            streams.push_back({ stream.data(), component_count * sizeof(float), kVectorStride });
        });

        std::vector<u32> remap(prim.positions.size());
        const size_t unique_count = 
            meshopt_generateVertexRemapMulti(
                remap.data(),
                prim.indices.data(), prim.indices.size(),
                prim.positions.size(),
                streams.data(), streams.size());
        RemapPrimitive(prim, remap, unique_count);

        // -- Order triangles for the vertex cache ---
        meshopt_optimizeVertexCache(prim.indices.data(), prim.indices.data(), prim.indices.size(), prim.positions.size());

        // -- Order vertices by first use. Last, because it depends on triangle order ---
        remap.resize(prim.positions.size());
        const size_t used_count = 
            meshopt_optimizeVertexFetchRemap(
                remap.data(),
                prim.indices.data(), prim.indices.size(),
                prim.positions.size());
                
        RemapPrimitive(prim, remap, used_count);
    }

    void BuildPrimitiveMeshlets(IntermediateMesh::Primitive& prim, const MeshletSettings& settings)
    {
        // Back faces of a two-sided material are visible, so cone culling would
        // remove geometry that should be drawn.
        const bool  use_cones   = (prim.pso_flags & PSOFlags::kTwoSided) == 0 && settings.cone_weight > 0.0f;
        const float cone_weight = use_cones ? settings.cone_weight : 0.0f;

        const float* positions    = reinterpret_cast<const float*>(prim.positions.data());
        const size_t vertex_count = prim.positions.size();

        std::vector<meshopt_Meshlet> meshlets(
            meshopt_buildMeshletsBound(prim.indices.size(), settings.max_vertices, settings.max_triangles));

        // Worst case sizes, trimmed below.
        prim.meshlet_vertices.resize(prim.indices.size());
        prim.meshlet_triangles.resize(prim.indices.size());

        meshlets.resize(meshopt_buildMeshlets(
            meshlets.data(), prim.meshlet_vertices.data(), prim.meshlet_triangles.data(),
            prim.indices.data(), prim.indices.size(),
            positions, vertex_count, kVectorStride,
            settings.max_vertices, settings.max_triangles, cone_weight));

        size_t vertices_used  = 0;
        size_t triangles_used = 0;

        prim.meshlets.clear();
        prim.meshlets.reserve(meshlets.size());
        for (const meshopt_Meshlet& meshlet : meshlets)
        {
            u32* vertices  = &prim.meshlet_vertices[meshlet.vertex_offset];
            u8*  triangles = &prim.meshlet_triangles[meshlet.triangle_offset];

            meshopt_optimizeMeshlet(vertices, triangles, meshlet.triangle_count, meshlet.vertex_count);

            const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
                vertices, triangles, meshlet.triangle_count, positions, vertex_count, kVectorStride);

            IntermediateMesh::Meshlet& out = prim.meshlets.emplace_back();
            out.vertex_offset   = meshlet.vertex_offset;
            out.triangle_offset = meshlet.triangle_offset;
            out.vertex_count    = meshlet.vertex_count;
            out.triangle_count  = meshlet.triangle_count;

            std::copy_n(bounds.center, 3, out.center);
            out.radius = bounds.radius;

            // The defaults never cull.
            if (use_cones)
            {
                std::copy_n(bounds.cone_axis, 3, out.cone_axis);
                out.cone_cutoff = bounds.cone_cutoff;
            }

            vertices_used  = std::max<size_t>(vertices_used, meshlet.vertex_offset + meshlet.vertex_count);
            triangles_used = std::max<size_t>(triangles_used, meshlet.triangle_offset + meshlet.triangle_count * 3);
        }

        prim.meshlet_vertices.resize(vertices_used);
        prim.meshlet_triangles.resize(triangles_used);
    }
}

void phx::cook::OptimizeMesh(IntermediateMesh& mesh)
{
    for (IntermediateMesh::Primitive& prim : mesh.primitives)
        OptimizePrimitive(prim);
}

bool phx::cook::BuildMeshlets(IntermediateMesh& mesh, const MeshletSettings& settings)
{
    if (!settings.enabled)
        return true;

    // The limits meshoptimizer supports.
    const bool valid =
        settings.max_vertices  >= 3 && settings.max_vertices  <= 256 &&
        settings.max_triangles >= 1 && settings.max_triangles <= 512 &&
        settings.cone_weight >= 0.0f && settings.cone_weight <= 1.0f;
    if (!valid)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Mesh '{0}': meshlet settings out of range ({1} vertices, {2} triangles, cone weight {3})",
            mesh.name, settings.max_vertices, settings.max_triangles, settings.cone_weight);
        return false;
    }

    for (IntermediateMesh::Primitive& prim : mesh.primitives)
        BuildPrimitiveMeshlets(prim, settings);

    return true;
}
