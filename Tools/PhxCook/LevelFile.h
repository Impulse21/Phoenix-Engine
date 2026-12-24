#pragma once

#include <PhxEngine/Core/PhxDefines.h>

#include <string>
#include <string_view>
#include <vector>

namespace phx::cook
{
    inline constexpr u32    kLevelFileVersion      = 1;
    inline constexpr size_t kMaxEntityNameLength   = 64;

    // One component field value, typed by its JSON shape. The parser knows nothing
    // about individual components: checking a field against components.schema.json,
    // and converting it into the engine struct, is each component's Cook_ function's job.
    // Schema types map as: color -> Vec3, enum -> String. A float field written as a
    // whole number (e.g. 1) arrives as Int, so Cook_ functions should accept both.
    struct FieldValue
    {
        enum class Kind { Bool, Int, Float, String, Vec3 };

        Kind        kind    = Kind::Bool;
        bool        b       = false;
        i64         i       = 0;
        float       f       = 0.0f;
        std::string s;
        float       v[3]    = {};
    };

    struct ComponentField
    {
        std::string name;
        FieldValue  value;
    };

    struct ComponentDesc
    {
        std::string                 name;
        std::vector<ComponentField> fields;

        const FieldValue* FindField(std::string_view field_name) const
        {
            for (const ComponentField& field : fields)
                if (field.name == field_name)
                    return &field.value;
            return nullptr;
        }
    };

    struct Point2
    {
        float x = 0.0f;
        float y = 0.0f;
    };

    struct EntityDesc
    {
        std::string                 name;
        float                       t[3] = {};
        float                       q[4] = { 0.0f, 0.0f, 0.0f, 1.0f };   // x, y, z, w
        std::vector<ComponentDesc>  components;

        // GrassRegion only: flat polygons in world XY, at height z.
        float                       z = 0.0f;
        std::vector<std::vector<Point2>> polygons;

        const ComponentDesc* FindComponent(std::string_view component_name) const
        {
            for (const ComponentDesc& component : components)
                if (component.name == component_name)
                    return &component;
            return nullptr;
        }
    };

    struct PieceTransform
    {
        float t[3] = {};
        float q[4] = { 0.0f, 0.0f, 0.0f, 1.0f };   // x, y, z, w
    };

    // Every placement of one kit piece that has no identity ("static_pieces" in the file),
    // grouped so the cook can fill one instance buffer per piece.
    struct StaticPieceGroup
    {
        std::string                 piece;      // resolved to a cooked mesh path by the cook
        std::vector<PieceTransform> transforms;
    };

    struct UniqueMeshDesc
    {
        std::string name;
        u32         tris        = 0;
        bool        shadow_only = false;    // in the BVH, skipped by the raster pass
    };

    struct LevelFile
    {
        std::string                 name;
        std::string                 content_hash;           // SHA-1 the exporter computed over the content
        std::vector<std::string>    kits;                   // kit IDs this level uses
        std::string                 geometry;               // geo glb file name, empty if the level has none
        float                       bounds_min[3] = {};     // origin_bounds: piece origins and unique meshes,
        float                       bounds_max[3] = {};     // not piece extents
        std::vector<StaticPieceGroup> static_pieces;
        std::vector<EntityDesc>     entities;
        std::vector<UniqueMeshDesc> unique_meshes;
    };

    bool ParseLevelFile(const char* path, LevelFile& out);
}
