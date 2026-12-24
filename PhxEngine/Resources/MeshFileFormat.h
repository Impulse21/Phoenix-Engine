#pragma once

#include "ResourceFileFormat.h"

namespace phx::resources
{
    constexpr u32 kMeshFileMagic   = MakeTag('P', 'X', 'M', 'S');
    constexpr u16 kMeshFileVersion = 1;

    // MeshResource::CpuData.
    constexpr u32 kMeshChunkType_Cpu      = MakeTag('C', 'P', 'U', '\0');

    // Vertex streams, then indices. Uploaded as is.
    constexpr u32 kMeshChunkType_Geometry = MakeTag('G', 'E', 'O', 'M');

    // Optional. Starts with a MeshletChunkHeader. Uploaded as is.
    constexpr u32 kMeshChunkType_Meshlets = MakeTag('M', 'L', 'E', 'T');

    // Optional. BlasGeometry[], one per draw and in the same order. Only describes the
    // geometry chunk, so a BLAS build never needs DrawInfo or the vertex stream headers.
    constexpr u32 kMeshChunkType_Blas     = MakeTag('B', 'L', 'A', 'S');

    // Byte offsets are into the geometry chunk.
    struct BlasGeometry
    {
        u32 position_byte_offset;   // Tightly packed float3
        u32 vertex_count;
        u32 index_byte_offset;      // u32 indices
        u32 index_count;
    };
    static_assert(sizeof(BlasGeometry) == 16);

    // Byte offsets are from the start of the meshlet chunk.
    struct MeshletChunkHeader
    {
        u32 draw_range_count;           // Same as CpuData::draw_info_count
        u32 draw_ranges_byte_offset;    // MeshletDrawRange[], one per draw
        u32 meshlet_count;
        u32 meshlets_byte_offset;       // MeshletData[]
        u32 vertices_byte_offset;       // u32[], each a vertex index into the draw's streams
        u32 triangles_byte_offset;      // u8[], three per triangle, each local to the meshlet
    };
    static_assert(sizeof(MeshletChunkHeader) == 24);

    struct MeshletDrawRange
    {
        u32 first_meshlet;
        u32 meshlet_count;
    };
    static_assert(sizeof(MeshletDrawRange) == 8);

    struct MeshletData
    {
        u32 vertex_offset;      // First entry in the chunk's vertices
        u32 triangle_offset;    // First entry in the chunk's triangles
        u32 vertex_count;
        u32 triangle_count;

        float center[3];
        float radius;

        // The meshlet faces away from the camera when
        //   dot(center - camera, cone_axis) >= cone_cutoff * length(center - camera) + radius
        float cone_axis[3];
        float cone_cutoff;
    };
    static_assert(sizeof(MeshletData) == 48);
}
