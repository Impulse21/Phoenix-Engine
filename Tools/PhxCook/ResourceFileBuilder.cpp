#include <PhxCook/ResourceFileBuilder.h>

#include <PhxEngine/Core/BinaryBuilder.h>

#include <cstring>
#include <limits>

using namespace phx;
using namespace phx::cook;

phx::cook::ResourceFileBuilder::ResourceFileBuilder(u32 magic, u16 version, u64 source_hash)
    : m_magic(magic)
    , m_version(version)
    , m_source_hash(source_hash)
    , m_strings(1, '\0')
{
}

u32 phx::cook::ResourceFileBuilder::AddString(std::string_view string)
{
    if (string.empty())
        return 0;

    const u32 offset = static_cast<u32>(m_strings.size());
    m_strings.append(string);
    m_strings.push_back('\0');
    return offset;
}

u32 phx::cook::ResourceFileBuilder::AddDependency(u32 file_magic, std::string_view virtual_path)
{
    for (size_t i = 0; i < m_dependencies.size(); ++i)
    {
        if (virtual_path == &m_strings[m_dependencies[i].path_offset])
            return static_cast<u32>(i);
    }

    m_dependencies.push_back({ .file_magic = file_magic, .path_offset = AddString(virtual_path) });
    return static_cast<u32>(m_dependencies.size() - 1);
}

void phx::cook::ResourceFileBuilder::AddChunk(u32 type, MemoryBuffer data)
{
    m_chunks.push_back({ type, std::move(data) });
}

Result<MemoryBuffer> phx::cook::ResourceFileBuilder::Build()
{
    if (!m_dependencies.empty())
    {
        MemoryBuffer data(m_dependencies.size() * sizeof(resources::DependencyEntry));
        std::memcpy(data.Data(), m_dependencies.data(), data.Size());
        AddChunk(resources::kChunkType_Dependencies, std::move(data));
    }

    if (m_strings.size() > 1)
    {
        MemoryBuffer data(m_strings.size());
        std::memcpy(data.Data(), m_strings.data(), data.Size());
        AddChunk(resources::kChunkType_Strings, std::move(data));
    }

    // -- Reserve ---
    BinaryBuilder builder;
    const OffsetHandle header_offset = builder.Reserve<resources::ResourceFileHeader>();
    const OffsetHandle table_offset  = builder.ReserveArray<resources::ChunkEntry>(m_chunks.size());

    std::vector<OffsetHandle> chunk_offsets;
    chunk_offsets.reserve(m_chunks.size());
    for (const Chunk& chunk : m_chunks)
        chunk_offsets.push_back(builder.Reserve(chunk.data.Size(), resources::kChunkAlignment));

    if (builder.GetSize() > std::numeric_limits<u32>::max())
        return Unexpected(ResultError::Failure);

    // -- Place ---
    builder.Commit();

    auto* header = builder.PlaceType<resources::ResourceFileHeader>(header_offset);
    header->magic               = m_magic;
    header->version             = m_version;
    header->chunk_count         = static_cast<u16>(m_chunks.size());
    header->source_content_hash = m_source_hash;

    auto* table = builder.PlaceType<resources::ChunkEntry>(table_offset);
    for (size_t i = 0; i < m_chunks.size(); ++i)
    {
        const MemoryBuffer& data = m_chunks[i].data;

        table[i].type              = m_chunks[i].type;
        table[i].compression       = resources::ChunkCompression::None;
        table[i].offset            = static_cast<u32>(chunk_offsets[i]);
        table[i].size              = static_cast<u32>(data.Size());
        table[i].uncompressed_size = static_cast<u32>(data.Size());

        std::memcpy(builder.Place(chunk_offsets[i]), data.Data(), data.Size());
    }

    return builder.Finalize();
}
