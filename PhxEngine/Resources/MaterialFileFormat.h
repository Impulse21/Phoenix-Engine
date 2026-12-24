#pragma once

#include "ResourceFileFormat.h"

namespace phx::resources
{
    constexpr u32 kMaterialFileMagic     = MakeTag('P', 'X', 'M', 'T');
    constexpr u16 kMaterialFileVersion   = 1;

    // MaterialResource::CpuData.
    constexpr u32 kMaterialChunkType_Cpu = MakeTag('C', 'P', 'U', '\0');

    enum class MaterialDomain : u32
    {
        Opaque,
        Masked,
        Transparent,
    };

    enum class MaterialParamType : u32
    {
        Float,
        Float3,
        Float4,
        Texture,
    };

    // A named value for the material's archetype. Anything the archetype has that
    // the file does not name keeps the archetype's default.
    struct MaterialParam
    {
        u32               name_offset;  // In the strings chunk
        MaterialParamType type;
        union
        {
            float value[4];             // Unused components are 0
            u32   dependency;           // Texture: index into the dependencies chunk
        };
    };
    static_assert(sizeof(MaterialParam) == 24);
}
