#include "LevelCook.h"
#include "AssetCook.h"
#include "CookFiles.h"
#include "LevelFile.h"
#include "ResourceFileBuilder.h"

#include <PhxEngine/Core/BinaryBuilder.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Resources/CookedPathBuilder.h>
#include <PhxEngine/Resources/LevelFileFormat.h>
#include <PhxEngine/Resources/MeshFileFormat.h>

#include <PhxCook/Importers/GltfImporter.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

using namespace phx;
using namespace phx::cook;

namespace
{
    using resources::LevelTransform;

    // Every placement of one mesh.
    struct MeshGroup
    {
        std::string                 mesh_path;  // "resources://" path of the cooked mesh
        u32                         flags = 0;  // resources::LevelMeshFlags
        std::vector<LevelTransform> transforms;
    };

    void NormalizeQuaternion(float (&q)[4])
    {
        const float length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        for (float& component : q)
            component /= length;
    }

    // Blender is Z up, the engine is Y up: (x, y, z) becomes (x, z, -y).
    LevelTransform FromBlender(const PieceTransform& in)
    {
        LevelTransform out = {
            .position = { in.t[0], in.t[2], -in.t[1] },
            .rotation = { in.q[0], in.q[2], -in.q[1], in.q[3] },
            .scale    = { 1.0f, 1.0f, 1.0f },
        };
        NormalizeQuaternion(out.rotation); // The exporter rounds it
        return out;
    }

    // m is column major. Returns false if the matrix is flat in some axis, or is
    // sheared, which position, rotation and scale cannot express.
    bool DecomposeMatrix(const float (&m)[16], LevelTransform& out)
    {
        float axis[3][3];
        for (int i = 0; i < 3; ++i)
        {
            std::copy_n(&m[i * 4], 3, axis[i]);
            out.position[i] = m[12 + i];
            out.scale[i]    = std::hypot(axis[i][0], axis[i][1], axis[i][2]);
            if (!(out.scale[i] > 1e-8f))
                return false;

            for (float& component : axis[i])
                component /= out.scale[i];
        }

        const auto dot = [&](int a, int b)
        {
            return axis[a][0] * axis[b][0] + axis[a][1] * axis[b][1] + axis[a][2] * axis[b][2];
        };
        constexpr float kMaxShear = 1e-3f;
        if (std::abs(dot(0, 1)) > kMaxShear || std::abs(dot(1, 2)) > kMaxShear || std::abs(dot(2, 0)) > kMaxShear)
            return false;

        // A mirrored matrix is a rotation with one axis scaled by a negative value.
        const float determinant =
            axis[0][0] * (axis[1][1] * axis[2][2] - axis[1][2] * axis[2][1]) -
            axis[0][1] * (axis[1][0] * axis[2][2] - axis[1][2] * axis[2][0]) +
            axis[0][2] * (axis[1][0] * axis[2][1] - axis[1][1] * axis[2][0]);
        if (determinant < 0.0f)
        {
            out.scale[0] = -out.scale[0];
            for (float& component : axis[0])
                component = -component;
        }

        // Start from the largest component, so nothing divides by a value near zero.
        const float trace = axis[0][0] + axis[1][1] + axis[2][2];
        float (&q)[4] = out.rotation;
        if (trace > 0.0f)
        {
            const float s = 2.0f * std::sqrt(1.0f + trace);
            q[0] = (axis[1][2] - axis[2][1]) / s;
            q[1] = (axis[2][0] - axis[0][2]) / s;
            q[2] = (axis[0][1] - axis[1][0]) / s;
            q[3] = 0.25f * s;
        }
        else
        {
            int i = 0;
            if (axis[1][1] > axis[0][0]) i = 1;
            if (axis[2][2] > axis[i][i]) i = 2;
            const int j = (i + 1) % 3;
            const int k = (i + 2) % 3;

            const float s = 2.0f * std::sqrt(std::max(0.0f, 1.0f + axis[i][i] - axis[j][j] - axis[k][k]));
            q[i] = 0.25f * s;
            q[j] = (axis[i][j] + axis[j][i]) / s;
            q[k] = (axis[i][k] + axis[k][i]) / s;
            q[3] = (axis[j][k] - axis[k][j]) / s;
        }
        NormalizeQuaternion(q);
        return true;
    }

    // Kits cook first, so a piece with no cooked mesh is a wrong name or a missing kit.
    bool AddKitPieces(const LevelFile& level, const char* out_dir, std::vector<MeshGroup>& groups)
    {
        bool ok = true;
        for (const StaticPieceGroup& piece : level.static_pieces)
        {
            MeshGroup group;
            for (const std::string& kit : level.kits)
            {
                const std::string path = resources::CookedMeshPath(kit, piece.piece);

                std::error_code error;
                if (!std::filesystem::is_regular_file(ToOutputPath(out_dir, path), error))
                    continue;

                if (!group.mesh_path.empty())
                {
                    PHX_LOG_ERROR(Log::Channels::App, "Piece '{0}' is in more than one of the level's kits: '{1}' and '{2}'", piece.piece, group.mesh_path, path);
                    ok = false;
                }
                group.mesh_path = path;
            }

            if (group.mesh_path.empty())
            {
                PHX_LOG_ERROR(Log::Channels::App, "Piece '{0}' has no cooked mesh in any of the level's kits", piece.piece);
                ok = false;
                continue;
            }

            group.transforms.reserve(piece.transforms.size());
            for (const PieceTransform& transform : piece.transforms)
                group.transforms.push_back(FromBlender(transform));
            groups.push_back(std::move(group));
        }
        return ok;
    }

    // Cooks and places the meshes that belong to this level only, such as terrain.
    bool AddLevelGeometry(const LevelFile& level, const LevelCookArgs& args, std::vector<MeshGroup>& groups)
    {
        const std::string glb_path = (std::filesystem::path(args.level_json_path).parent_path() / level.geometry).string();

        Result<IntermediateAssets> result = GltfImporter::ImportScene(glb_path.c_str());
        if (result.HasError())
        {
            PHX_LOG_ERROR(Log::Channels::App, "Failed to import the geometry of level '{0}'", level.name);
            return false;
        }

        IntermediateAssets& assets = result.GetValue();

        std::unordered_map<std::string, u32> flags_by_name;
        for (const UniqueMeshDesc& mesh : level.unique_meshes)
            flags_by_name[mesh.name] = mesh.shadow_only ? resources::LevelMesh_ShadowOnly : 0;

        bool ok = true;
        const size_t first_group = groups.size();
        for (const IntermediateNode& node : assets.nodes)
        {
            u32 flags = 0;
            if (const auto itr = flags_by_name.find(node.name); itr != flags_by_name.end())
            {
                flags = itr->second;
                flags_by_name.erase(itr);
            }

            LevelTransform transform;
            if (!DecomposeMatrix(node.world_transform, transform))
            {
                PHX_LOG_ERROR(Log::Channels::App, "Mesh '{0}' is sheared or has a scale of 0. Apply its scale in Blender (Ctrl+A)", node.name);
                ok = false;
                continue;
            }

            const std::string path = resources::CookedMeshPath(level.name, assets.meshes[node.mesh_index].name);
            auto group = std::find_if(groups.begin() + first_group, groups.end(),
                [&](const MeshGroup& other) { return other.mesh_path == path && other.flags == flags; });
            if (group == groups.end())
                group = groups.insert(groups.end(), MeshGroup{ .mesh_path = path, .flags = flags });
            group->transforms.push_back(transform);
        }

        // Whatever is left was listed by the level, but never found.
        for (const UniqueMeshDesc& mesh : level.unique_meshes)
        {
            if (flags_by_name.contains(mesh.name))
            {
                PHX_LOG_ERROR(Log::Channels::App, "Level '{0}': unique mesh '{1}' is not in '{2}'", level.name, mesh.name, glb_path);
                ok = false;
            }
        }

        return ok && CookAssets(assets, level.name, args.platform, args.out_dir);
    }

    MemoryBuffer BuildMeshesChunk(const std::vector<MeshGroup>& groups, ResourceFileBuilder& file)
    {
        size_t transform_count = 0;
        for (const MeshGroup& group : groups)
            transform_count += group.transforms.size();

        // -- Reserve ---
        BinaryBuilder builder;
        const OffsetHandle meshes_offset     = builder.Reserve<resources::LevelMeshes>();
        const OffsetHandle groups_offset     = builder.ReserveArray<resources::LevelMeshGroup>(groups.size());
        const OffsetHandle transforms_offset = builder.ReserveArray<LevelTransform>(transform_count);

        // -- Place ---
        builder.Commit();

        auto* out_groups     = builder.PlaceType<resources::LevelMeshGroup>(groups_offset);
        auto* out_transforms = builder.PlaceType<LevelTransform>(transforms_offset);

        auto* meshes = builder.PlaceType<resources::LevelMeshes>(meshes_offset);
        meshes->group_count     = static_cast<u32>(groups.size());
        meshes->transform_count = static_cast<u32>(transform_count);
        meshes->groups.Set(out_groups);
        meshes->transforms.Set(out_transforms);

        u32 first_transform = 0;
        for (size_t i = 0; i < groups.size(); ++i)
        {
            const MeshGroup& group = groups[i];

            out_groups[i].mesh_dependency = file.AddDependency(resources::kMeshFileMagic, group.mesh_path);
            out_groups[i].flags           = group.flags;
            out_groups[i].first_transform = first_transform;
            out_groups[i].transform_count = static_cast<u32>(group.transforms.size());

            std::copy(group.transforms.begin(), group.transforms.end(), out_transforms + first_transform);
            first_transform += out_groups[i].transform_count;
        }

        return builder.Finalize();
    }
}

bool phx::cook::CookLevel(const LevelCookArgs& args)
{
    PHX_LOG_INFO(Log::Channels::App, "Cooking level '{}' for '{}' -> '{}'",
        args.level_json_path, args.platform, args.out_dir);

    LevelFile level;
    if (!ParseLevelFile(args.level_json_path, level) || !IsValidFileName(level.name))
        return false;

    std::vector<MeshGroup> groups;
    if (!AddKitPieces(level, args.out_dir, groups))
        return false;
    if (!level.geometry.empty() && !AddLevelGeometry(level, args, groups))
        return false;

    // TODO: Validate component fields against components.schema.json.
    // TODO: Write entities and their components, in their own chunk.
    if (!level.entities.empty())
        PHX_LOG_WARN(Log::Channels::App, "Level '{}': {} entities are left out, entities are not cooked yet", level.name, level.entities.size());

    const MemoryBuffer source = ReadOsFile(args.level_json_path);
    ResourceFileBuilder file(resources::kLevelFileMagic, resources::kLevelFileVersion, resources::HashBytes(source.Data(), source.Size()));
    file.AddChunk(resources::kLevelChunkType_Meshes, BuildMeshesChunk(groups, file));

    const Result<MemoryBuffer> bytes = file.Build();
    if (bytes.HasError())
    {
        PHX_LOG_ERROR(Log::Channels::App, "Level '{0}': could not build the cooked file", level.name);
        return false;
    }

    if (!WriteOsFile(ToOutputPath(args.out_dir, resources::CookedLevelPath(level.name)), bytes.GetValue()))
        return false;

    size_t placement_count = 0;
    for (const MeshGroup& group : groups)
        placement_count += group.transforms.size();

    PHX_LOG_INFO(Log::Channels::App, "Cooked level '{}': {} placements of {} meshes", level.name, placement_count, groups.size());
    return true;
}
