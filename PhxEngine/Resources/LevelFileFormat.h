#pragma once

#include <PhxEngine/Core/RelativePtr.h>

#include "ResourceFileFormat.h"

namespace phx::resources
{
    constexpr u32 kLevelFileMagic   = MakeTag('P', 'X', 'L', 'V');
    constexpr u16 kLevelFileVersion = 1;

    // LevelMeshes: every mesh the level places that is not an entity.
    constexpr u32 kLevelChunkType_Meshes = MakeTag('M', 'E', 'S', 'H');

    // World space, Y up. Applied as scale, then rotation, then position.
    struct LevelTransform
    {
        float position[3];
        float rotation[4];      // Quaternion: x, y, z, w
        float scale[3];
    };
    static_assert(sizeof(LevelTransform) == 40);

    enum LevelMeshFlags : u32
    {
        LevelMesh_ShadowOnly = 1 << 0,  // Casts shadows, but is not drawn
    };

    // Every placement of one mesh.
    struct LevelMeshGroup
    {
        u32 mesh_dependency;    // Index into the dependencies chunk
        u32 flags;              // LevelMeshFlags
        u32 first_transform;
        u32 transform_count;
    };
    static_assert(sizeof(LevelMeshGroup) == 16);

    struct LevelMeshes
    {
        u32 group_count;
        u32 transform_count;    // Over all groups
        RelativePtr<LevelMeshGroup> groups;
        RelativePtr<LevelTransform> transforms;
    };
    static_assert(sizeof(LevelMeshes) == 16);
}
