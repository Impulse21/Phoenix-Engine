#pragma once

#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/Result.h>

#include <string>

namespace phx::cook
{
    struct IntermediateKit;
    struct IntermediateMaterial;

    // Returns the contents of a cooked material file, see MaterialFileFormat.h.
    // Textures are referred to by their cooked path. Errors are logged.
    Result<MemoryBuffer> CookMaterial(const IntermediateMaterial& material, const IntermediateKit& kit, const std::string& kit_name);
}
