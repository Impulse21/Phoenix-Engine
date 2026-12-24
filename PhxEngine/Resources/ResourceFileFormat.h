#pragma once

#include <cstdint>
#include <cstddef>

namespace phx::resources
{
    constexpr u32 MakeTag(char a, char b, char c, char d)
    {
        return (static_cast<u32>(a) << 0) | (static_cast<u32>(b) << 8) |
               (static_cast<u32>(c) << 16) | (static_cast<u32>(d) << 24);
    }

    // Every cooked file:
    //
    //   ResourceFileHeader
    //   ChunkEntry[chunk_count]
    //   chunk data, each chunk aligned to kChunkAlignment
    //
    // Chunks are found by type, never by position. A loader ignores types it does
    // not know, so adding or dropping an optional chunk needs no version bump.
    // Bump the file type's version when the layout of an existing chunk changes.
    struct ResourceFileHeader
    {
        u32 magic;                  // File type, e.g. kMeshFileMagic
        u16 version;
        u16 chunk_count;
        u64 source_content_hash;    // Hash of the file this was cooked from
    };
    static_assert(sizeof(ResourceFileHeader) == 16);

    enum class ChunkCompression : u32
    {
        None = 0,
    };

    struct ChunkEntry
    {
        u32              type;
        ChunkCompression compression;
        u32              offset;            // From the start of the file
        u32              size;              // Bytes in the file
        u32              uncompressed_size; // Same as size when not compressed
    };
    static_assert(sizeof(ChunkEntry) == 20);

    constexpr u32 kChunkAlignment = 16;

    // -- Chunks any file type can have ---

    // Null terminated strings. Offset 0 is always the empty string.
    constexpr u32 kChunkType_Strings      = MakeTag('S', 'T', 'R', 'S');

    // DependencyEntry[], every file this one refers to directly.
    constexpr u32 kChunkType_Dependencies = MakeTag('D', 'E', 'P', 'S');

    constexpr u32 kInvalidDependency = ~0u;

    struct DependencyEntry
    {
        u32 file_magic;     // Type of the file referred to
        u32 path_offset;    // Virtual path, in the strings chunk
    };
    static_assert(sizeof(DependencyEntry) == 8);

    inline const ChunkEntry* FindChunk(const ChunkEntry* chunks, u16 chunk_count, u32 type)
    {
        for (u16 i = 0; i < chunk_count; ++i)
        {
            if (chunks[i].type == type)
                return &chunks[i];
        }
        return nullptr;
    }

    inline u64 HashBytes(const byte* data, size_t size)
    {
        u64 hash = 14695981039346656037ull;
        for (size_t i = 0; i < size; ++i)
        {
            hash ^= static_cast<u64>(data[i]);
            hash *= 1099511628211ull;
        }
        return hash;
    }

    // Returns "" for offset 0, and for an offset or file with no such string.
    inline const char* GetString(const ResourceFileHeader* header, const byte* file_base, u32 offset)
    {
        const auto* chunks = reinterpret_cast<const ChunkEntry*>(file_base + sizeof(ResourceFileHeader));
        const ChunkEntry* strings = FindChunk(chunks, header->chunk_count, kChunkType_Strings);
        if (!strings || offset >= strings->size)
            return "";

        return reinterpret_cast<const char*>(file_base + strings->offset + offset);
    }

    // Returns "" if there is no such dependency.
    inline const char* GetDependencyPath(const ResourceFileHeader* header, const byte* file_base, u32 index)
    {
        const auto* chunks = reinterpret_cast<const ChunkEntry*>(file_base + sizeof(ResourceFileHeader));
        const ChunkEntry* chunk = FindChunk(chunks, header->chunk_count, kChunkType_Dependencies);
        if (!chunk || index >= chunk->size / sizeof(DependencyEntry))
            return "";

        const auto* dependencies = reinterpret_cast<const DependencyEntry*>(file_base + chunk->offset);
        return GetString(header, file_base, dependencies[index].path_offset);
    }
}
