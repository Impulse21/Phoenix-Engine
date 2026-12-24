#pragma once

#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/Result.h>

namespace phx::cook
{
    struct IntermediateTexture;

    // Builds the mip chain, block compresses it in the format its role needs, and
    // returns the contents of a cooked texture file, see TextureFileFormat.h.
    // Expects RGBA8 pixels. Errors are logged.
    Result<MemoryBuffer> CookTexture(const IntermediateTexture& texture, u64 source_hash);
}
