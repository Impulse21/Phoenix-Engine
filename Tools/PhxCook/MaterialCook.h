#pragma once

#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/Result.h>

#include <string>

namespace phx::cook
{
    struct IntermediateAssets;
    struct IntermediateMaterial;

    // Returns the contents of a cooked material file, see MaterialFileFormat.h.
    // Textures are referred to by their cooked path. source_name is the kit or level
    // the assets come from. Errors are logged.
    Result<MemoryBuffer> CookMaterial(const IntermediateMaterial& material, const IntermediateAssets& assets, const std::string& source_name);
}
