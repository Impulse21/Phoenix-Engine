#include <PhxCook/MeshCook.h>

#include <PhxEngine/Core/BinaryBuilder.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Renderer/Shaders/PhxInterop.h>
#include <PhxEngine/Resources/CookedPathBuilder.h>
#include <PhxEngine/Resources/MaterialFileFormat.h>
#include <PhxEngine/Resources/MeshFileFormat.h>
#include <PhxEngine/Resources/MeshResource.h>

#include <PhxCook/Intermediate/IntermediateMesh.h>
#include <PhxCook/ResourceFileBuilder.h>

#include <meshoptimizer.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

using namespace phx;
using namespace phx::cook;

namespace
{
    using CpuData = resources::MeshResource::CpuData;

    // VertexStreamDesc packs a stream's offset into 27 bits.
    constexpr size_t kMaxStreamOffset = 0x07FFFFFF;

    // Calls fn(stream_type, stream, stride) for each vertex stream the primitive
    // has. Streams are stored tightly packed, unlike hlslpp's 16 byte vectors.
    template <typename TFn>
    void ForEachStream(const IntermediateMesh::Primitive& prim, const TFn& fn)
    {
        const auto visit = [&](renderer::VertexStreamType type, const auto& stream, size_t stride)
        {
            if (!stream.empty())
                fn(type, stream, stride);
        };

        visit(renderer::VertexStream_Position,  prim.positions,   sizeof(hlslpp::interop::float3));
        visit(renderer::VertexStream_Normal,    prim.normals,     sizeof(hlslpp::interop::float3));
        visit(renderer::VertexStream_Texcoord0, prim.texCoords_0, sizeof(hlslpp::interop::float2));
        visit(renderer::VertexStream_Texcoord1, prim.texCoords_1, sizeof(hlslpp::interop::float2));
        visit(renderer::VertexStream_Tangent,   prim.tangents,    sizeof(hlslpp::interop::float4));
        visit(renderer::VertexStream_Colour0,   prim.colour,      sizeof(hlslpp::interop::float3));
        visit(renderer::VertexStream_Joints0,   prim.joints_0,    sizeof(hlslpp::interop::uint4));
        visit(renderer::VertexStream_Weights0,  prim.weights_0,   sizeof(hlslpp::interop::float4));
    }

    // Also fills the parts of draws that describe the geometry.
    Result<MemoryBuffer> BuildGeometryChunk(const IntermediateMesh& mesh, std::vector<CpuData::DrawInfo>& draws)
    {
        // -- Reserve ---
        BinaryBuilder builder;

        std::vector<renderer::VertexStreamsHeader> headers(mesh.primitives.size());
        for (size_t i = 0; i < mesh.primitives.size(); ++i)
        {
            const IntermediateMesh::Primitive& prim = mesh.primitives[i];

            draws[i].stream_header_byte_offset = static_cast<u32>(builder.Reserve<renderer::VertexStreamsHeader>(16));

            bool fits = true;
            ForEachStream(prim, [&](renderer::VertexStreamType type, const auto& stream, size_t stride)
            {
                const OffsetHandle offset = builder.Reserve(stream.size() * stride, 16);
                fits = fits && offset <= kMaxStreamOffset;
                headers[i].desc[type].Set(static_cast<u32>(stride), static_cast<u32>(offset));
            });

            if (!fits)
            {
                PHX_LOG_ERROR(Log::Channels::App, "Mesh '{0}': vertex data is over the {1} MB limit", mesh.name, (kMaxStreamOffset + 1) >> 20);
                return Unexpected(ResultError::Failure);
            }
        }

        for (size_t i = 0; i < mesh.primitives.size(); ++i)
        {
            const std::vector<u32>& indices = mesh.primitives[i].indices;
            draws[i].index_count       = static_cast<u32>(indices.size());
            draws[i].index_byte_offset = static_cast<u32>(builder.ReserveArray<u32>(indices.size(), 16));
        }

        // -- Place ---
        builder.Commit();
        for (size_t i = 0; i < mesh.primitives.size(); ++i)
        {
            const IntermediateMesh::Primitive& prim = mesh.primitives[i];

            *builder.PlaceType<renderer::VertexStreamsHeader>(draws[i].stream_header_byte_offset) = headers[i];

            ForEachStream(prim, [&](renderer::VertexStreamType type, const auto& stream, size_t stride)
            {
                byte* dest = builder.PlaceType<byte>(headers[i].desc[type].GetOffset());
                for (size_t v = 0; v < stream.size(); ++v)
                    std::memcpy(dest + v * stride, &stream[v], stride);
            });

            std::memcpy(builder.Place(draws[i].index_byte_offset), prim.indices.data(), prim.indices.size() * sizeof(u32));
        }

        return builder.Finalize();
    }

    MemoryBuffer BuildBlasChunk(const IntermediateMesh& mesh, const std::vector<CpuData::DrawInfo>& draws, const MemoryBuffer& geometry)
    {
        // -- Reserve ---
        BinaryBuilder builder;
        const OffsetHandle entries_offset = builder.ReserveArray<resources::BlasGeometry>(draws.size());

        // -- Place ---
        builder.Commit();

        auto* entries = builder.PlaceType<resources::BlasGeometry>(entries_offset);
        for (size_t i = 0; i < draws.size(); ++i)
        {
            const auto* streams = reinterpret_cast<const renderer::VertexStreamsHeader*>(geometry.Data() + draws[i].stream_header_byte_offset);

            entries[i].position_byte_offset = streams->desc[renderer::VertexStream_Position].GetOffset();
            entries[i].vertex_count         = static_cast<u32>(mesh.primitives[i].positions.size());
            entries[i].index_byte_offset    = draws[i].index_byte_offset;
            entries[i].index_count          = draws[i].index_count;
        }

        return builder.Finalize();
    }

    MemoryBuffer BuildMeshletChunk(const IntermediateMesh& mesh)
    {
        size_t meshlet_count = 0, vertex_count = 0, triangle_index_count = 0;
        for (const IntermediateMesh::Primitive& prim : mesh.primitives)
        {
            meshlet_count        += prim.meshlets.size();
            vertex_count         += prim.meshlet_vertices.size();
            triangle_index_count += prim.meshlet_triangles.size();
        }

        // -- Reserve ---
        BinaryBuilder builder;
        const OffsetHandle header_offset    = builder.Reserve<resources::MeshletChunkHeader>();
        const OffsetHandle ranges_offset    = builder.ReserveArray<resources::MeshletDrawRange>(mesh.primitives.size(), 16);
        const OffsetHandle meshlets_offset  = builder.ReserveArray<resources::MeshletData>(meshlet_count, 16);
        const OffsetHandle vertices_offset  = builder.ReserveArray<u32>(vertex_count, 16);
        const OffsetHandle triangles_offset = builder.ReserveArray<u8>(triangle_index_count, 16);

        // -- Place ---
        builder.Commit();

        auto* header = builder.PlaceType<resources::MeshletChunkHeader>(header_offset);
        header->draw_range_count        = static_cast<u32>(mesh.primitives.size());
        header->draw_ranges_byte_offset = static_cast<u32>(ranges_offset);
        header->meshlet_count           = static_cast<u32>(meshlet_count);
        header->meshlets_byte_offset    = static_cast<u32>(meshlets_offset);
        header->vertices_byte_offset    = static_cast<u32>(vertices_offset);
        header->triangles_byte_offset   = static_cast<u32>(triangles_offset);

        auto* ranges    = builder.PlaceType<resources::MeshletDrawRange>(ranges_offset);
        auto* meshlets  = builder.PlaceType<resources::MeshletData>(meshlets_offset);
        auto* vertices  = builder.PlaceType<u32>(vertices_offset);
        auto* triangles = builder.PlaceType<u8>(triangles_offset);

        // The primitives' arrays are joined, so their offsets move by what came before.
        u32 meshlet_base = 0, vertex_base = 0, triangle_base = 0;
        for (size_t i = 0; i < mesh.primitives.size(); ++i)
        {
            const IntermediateMesh::Primitive& prim = mesh.primitives[i];

            ranges[i].first_meshlet = meshlet_base;
            ranges[i].meshlet_count = static_cast<u32>(prim.meshlets.size());

            for (const IntermediateMesh::Meshlet& meshlet : prim.meshlets)
            {
                resources::MeshletData& out = meshlets[meshlet_base++];
                out.vertex_offset   = vertex_base + meshlet.vertex_offset;
                out.triangle_offset = triangle_base + meshlet.triangle_offset;
                out.vertex_count    = meshlet.vertex_count;
                out.triangle_count  = meshlet.triangle_count;
                out.radius          = meshlet.radius;
                out.cone_cutoff     = meshlet.cone_cutoff;
                std::copy_n(meshlet.center, 3, out.center);
                std::copy_n(meshlet.cone_axis, 3, out.cone_axis);
            }

            std::copy(prim.meshlet_vertices.begin(), prim.meshlet_vertices.end(), vertices + vertex_base);
            std::copy(prim.meshlet_triangles.begin(), prim.meshlet_triangles.end(), triangles + triangle_base);
            vertex_base   += static_cast<u32>(prim.meshlet_vertices.size());
            triangle_base += static_cast<u32>(prim.meshlet_triangles.size());
        }

        return builder.Finalize();
    }

    void ComputeBounds(const IntermediateMesh& mesh, CpuData& out)
    {
        std::vector<float> positions; // x, y, z of every primitive
        for (const IntermediateMesh::Primitive& prim : mesh.primitives)
        {
            for (const hlslpp::float3& position : prim.positions)
            {
                float xyz[3];
                std::memcpy(xyz, &position, sizeof(xyz));
                positions.insert(positions.end(), xyz, xyz + 3);
            }
        }

        std::fill_n(out.bounds_min, 3, std::numeric_limits<float>::max());
        std::fill_n(out.bounds_max, 3, std::numeric_limits<float>::lowest());
        for (size_t i = 0; i < positions.size(); ++i)
        {
            out.bounds_min[i % 3] = std::min(out.bounds_min[i % 3], positions[i]);
            out.bounds_max[i % 3] = std::max(out.bounds_max[i % 3], positions[i]);
        }

        const meshopt_Bounds bounds = meshopt_computeSphereBounds(
            positions.data(), positions.size() / 3, sizeof(float) * 3, nullptr, 0);
        std::copy_n(bounds.center, 3, out.bounding_sphere);
        out.bounding_sphere[3] = bounds.radius;
    }

    MemoryBuffer BuildCpuChunk(const IntermediateMesh& mesh, const std::vector<CpuData::DrawInfo>& draws)
    {
        // -- Reserve ---
        BinaryBuilder builder;
        const OffsetHandle cpu_data_offset = builder.Reserve<CpuData>();
        const OffsetHandle draws_offset    = builder.ReserveArray<CpuData::DrawInfo>(draws.size());

        // -- Place ---
        builder.Commit();

        auto* cpu_data = builder.PlaceType<CpuData>(cpu_data_offset);
        ComputeBounds(mesh, *cpu_data);

        auto* draw_info = builder.PlaceType<CpuData::DrawInfo>(draws_offset);
        std::copy(draws.begin(), draws.end(), draw_info);
        cpu_data->draw_info.Set(draw_info);
        cpu_data->draw_info_count = static_cast<u32>(draws.size());

        return builder.Finalize();
    }
}

Result<MemoryBuffer> phx::cook::CookMesh(const IntermediateMesh& mesh, const std::string& source_name, u64 source_hash)
{
    ResourceFileBuilder file(resources::kMeshFileMagic, resources::kMeshFileVersion, source_hash);

    std::vector<CpuData::DrawInfo> draws(mesh.primitives.size());
    for (size_t i = 0; i < mesh.primitives.size(); ++i)
    {
        const IntermediateMesh::Primitive& prim = mesh.primitives[i];
        draws[i].material_dependency = prim.material_index == IntermediateMesh::kInvalidMaterialIndex
            ? resources::kInvalidDependency
            : file.AddDependency(resources::kMaterialFileMagic, resources::CookedMaterialPath(source_name, prim.material_name));
    }

    Result<MemoryBuffer> geometry = BuildGeometryChunk(mesh, draws);
    if (geometry.HasError())
        return Unexpected(geometry.GetError());

    MemoryBuffer blas = BuildBlasChunk(mesh, draws, geometry.GetValue());

    file.AddChunk(resources::kMeshChunkType_Cpu, BuildCpuChunk(mesh, draws));
    file.AddChunk(resources::kMeshChunkType_Geometry, std::move(geometry.GetValue()));

    const bool has_meshlets = std::any_of(mesh.primitives.begin(), mesh.primitives.end(),
        [](const IntermediateMesh::Primitive& prim) { return !prim.meshlets.empty(); });
    if (has_meshlets)
        file.AddChunk(resources::kMeshChunkType_Meshlets, BuildMeshletChunk(mesh));

    file.AddChunk(resources::kMeshChunkType_Blas, std::move(blas));

    Result<MemoryBuffer> bytes = file.Build();
    if (bytes.HasError())
        PHX_LOG_ERROR(Log::Channels::App, "Mesh '{0}': cooked file is over 4 GB", mesh.name);

    return bytes;
}
