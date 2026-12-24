#pragma once

#include <PhxEngine/Core/MemoryBuffer.h>

#include <string>

namespace phx::cook
{
    // PhxCook mounts nothing in the VFS, so these take operating system paths.

    // Returns an empty buffer if the file cannot be read.
    MemoryBuffer ReadOsFile(const char* path);

    // Creates missing folders. Errors are logged.
    bool WriteOsFile(const std::string& path, const MemoryBuffer& data);

    // Cooked files refer to each other by "resources://" path. The output
    // directory is what the engine mounts there.
    std::string ToOutputPath(const char* out_dir, const std::string& virtual_path);

    // Asset names become file names. Logs an error if this one cannot.
    bool IsValidFileName(const std::string& name);
}
