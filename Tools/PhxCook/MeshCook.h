#pragma once

#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/Result.h>

#include <string>

namespace phx::cook
{
    struct IntermediateMesh;

    // Returns the contents of a cooked mesh file, see MeshFileFormat.h. The
    // meshlet chunk is left out if BuildMeshlets has not run on the mesh.
    // Errors are logged.
    Result<MemoryBuffer> CookMesh(const IntermediateMesh& mesh, const std::string& source_name, u64 source_hash);
}
