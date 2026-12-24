#pragma once

#include <PhxEngine/Core/MemoryBuffer.h>
#include <PhxEngine/Core/PhxDefines.h>
#include <PhxEngine/Core/Result.h>
#include <PhxEngine/Resources/ResourceFileFormat.h>

#include <string>
#include <string_view>
#include <vector>

namespace phx::cook
{
    // Puts the parts every cooked file shares around a set of chunks: header,
    // chunk table, strings and dependencies. See ResourceFileFormat.h.
    class ResourceFileBuilder
    {
    public:
        ResourceFileBuilder(u32 magic, u16 version, u64 source_hash);

        // Returns the offset to store in the file. The empty string is always 0.
        u32 AddString(std::string_view string);

        // Returns the dependency's index. Adding the same path again returns the same index.
        u32 AddDependency(u32 file_magic, std::string_view virtual_path);

        // Chunks are written in the order they are added.
        void AddChunk(u32 type, MemoryBuffer data);

        // Call once, last. Fails if the file does not fit 32 bit offsets.
        Result<MemoryBuffer> Build();

    private:
        struct Chunk
        {
            u32          type;
            MemoryBuffer data;
        };

        u32 m_magic;
        u16 m_version;
        u64 m_source_hash;

        std::vector<Chunk>                      m_chunks;
        std::vector<resources::DependencyEntry> m_dependencies;
        std::string                             m_strings;
    };
}
