#pragma once

#include <string>
#include <vector>
#include <hlsl++.h>

#include <PhxEngine/Core/PhxDefines.h>

namespace phx::cook
{
	namespace PSOFlags
	{
		enum : uint16_t
		{
			kAlphaBlend = PHX_BIT(1),
			kAlphaTest  = PHX_BIT(2),
			kTwoSided   = PHX_BIT(3),
		};
	}

    struct IntermediateMesh
    {
        IntermediateMesh() = default;
        PHX_MOVE_ONLY(IntermediateMesh);

        // material_index of a primitive with no material. The largest value its 15 bits hold.
        static constexpr uint32_t kInvalidMaterialIndex = 0x7FFF;

        struct Meshlet
        {
            u32 vertex_offset   = 0;    // First entry in Primitive::meshlet_vertices
            u32 triangle_offset = 0;    // First entry in Primitive::meshlet_triangles
            u32 vertex_count    = 0;
            u32 triangle_count  = 0;    // Uses triangle_count * 3 entries

            // Bounding sphere, in mesh space.
            float center[3] = {};
            float radius    = 0.0f;

            // Normal cone. The meshlet faces away from the camera when
            //   dot(center - camera, cone_axis) >= cone_cutoff * length(center - camera) + radius
            // The defaults never pass that test, two-sided materials keep them.
            float cone_axis[3] = {};
            float cone_cutoff  = 1.0f;
        };

        struct Primitive
        {
            std::vector<hlslpp::float3> positions;
            std::vector<hlslpp::float3> normals;
            std::vector<hlslpp::float2> texCoords_0;
            std::vector<hlslpp::float2> texCoords_1;
            std::vector<hlslpp::float4> tangents;
            std::vector<hlslpp::float3> colour;
            std::vector<hlslpp::uint4> joints_0;
            std::vector<hlslpp::float4> weights_0;

		    std::vector<u32> indices;

            // Filled by BuildMeshlets. indices stays valid alongside these.
            std::vector<Meshlet> meshlets;
            std::vector<u32>     meshlet_vertices;  // Index into the vertex streams
            std::vector<u8>      meshlet_triangles; // Three per triangle, each local to the meshlet's vertices

            std::string material_name;

            union
            {
                uint32_t hash;
                struct {
                    uint32_t pso_flags : 16;
                    uint32_t index_32 : 1;
                    uint32_t material_index : 15;
                };
            };
        };

        std::string name;
        std::vector<Primitive> primitives;
    };
}