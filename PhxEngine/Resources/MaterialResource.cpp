#include "MaterialResource.h"
#include "MaterialFileFormat.h"

#include <PhxEngine/Core/Log.h>
#include <PhxEngine/VFS/VFS.h>

#include <cstddef>
#include <cstring>

using namespace phx;
using namespace phx::resources;

namespace
{
    constexpr Log::Channel k_log = { "MaterialResource" };

    // TODO: Replace this table and the defaults with the material archetype and
    // shader reflection.
    struct ParamField
    {
        const char*       name;
        MaterialParamType type;
        size_t            offset;
    };

    constexpr ParamField kStandardPbrFields[] =
    {
        { "base_colour_factor",         MaterialParamType::Float4,  offsetof(renderer::MaterialData, base_colour_factor) },
        { "emissive_factor",            MaterialParamType::Float3,  offsetof(renderer::MaterialData, emissive_factor) },
        { "metallic_factor",            MaterialParamType::Float,   offsetof(renderer::MaterialData, metallic_factor) },
        { "roughness_factor",           MaterialParamType::Float,   offsetof(renderer::MaterialData, roughness_factor) },
        { "normal_scale",               MaterialParamType::Float,   offsetof(renderer::MaterialData, normal_scale) },
        { "occlusion_strength",         MaterialParamType::Float,   offsetof(renderer::MaterialData, occlusion_strength) },
        { "alpha_cutoff",               MaterialParamType::Float,   offsetof(renderer::MaterialData, alpha_cutoff) },
        { "base_colour_texture",        MaterialParamType::Texture, offsetof(renderer::MaterialData, base_colour_texture) },
        { "normal_texture",             MaterialParamType::Texture, offsetof(renderer::MaterialData, normal_texture) },
        { "metallic_roughness_texture", MaterialParamType::Texture, offsetof(renderer::MaterialData, metallic_roughness_texture) },
        { "occlusion_texture",          MaterialParamType::Texture, offsetof(renderer::MaterialData, occlusion_texture) },
        { "emissive_texture",           MaterialParamType::Texture, offsetof(renderer::MaterialData, emissive_texture) },
    };

    renderer::MaterialData GetStandardPbrDefaults()
    {
        renderer::MaterialData data = {};
        data.base_colour_factor         = hlslpp::float4(1.0f, 1.0f, 1.0f, 1.0f);
        data.metallic_factor            = 1.0f;
        data.roughness_factor           = 1.0f;
        data.normal_scale               = 1.0f;
        data.occlusion_strength         = 1.0f;
        data.alpha_cutoff               = 0.5f;
        data.base_colour_texture        = rhi::kInvalidDescriptorIndex;
        data.normal_texture             = rhi::kInvalidDescriptorIndex;
        data.metallic_roughness_texture = rhi::kInvalidDescriptorIndex;
        data.occlusion_texture          = rhi::kInvalidDescriptorIndex;
        data.emissive_texture           = rhi::kInvalidDescriptorIndex;
        return data;
    }

    size_t GetValueSize(MaterialParamType type)
    {
        switch (type)
        {
            case MaterialParamType::Float:  return sizeof(float);
            case MaterialParamType::Float3: return sizeof(float) * 3;
            case MaterialParamType::Float4: return sizeof(float) * 4;
            default:                        return 0;
        }
    }

    // A parameter that cannot be applied is logged, and its field keeps the default.
    void ApplyParam(const ResourceFileHeader* header, const byte* file_base, const MaterialParam& param, MaterialResource& res)
    {
        const char* name = GetString(header, file_base, param.name_offset);

        const ParamField* field = nullptr;
        for (const ParamField& candidate : kStandardPbrFields)
        {
            if (std::strcmp(candidate.name, name) == 0)
                field = &candidate;
        }

        if (!field || field->type != param.type)
        {
            PHX_LOG_WARN(k_log, "Material parameter '{0}' is unknown or has the wrong type, ignoring it", name);
            return;
        }

        byte* dest = reinterpret_cast<byte*>(&res.gpu_data) + field->offset;
        if (param.type != MaterialParamType::Texture)
        {
            std::memcpy(dest, param.value, GetValueSize(param.type));
            return;
        }

        const char* path = GetDependencyPath(header, file_base, param.dependency);
        RefCountPtr<TextureResource> texture = LoadTextureResource(path);
        if (!texture)
        {
            PHX_LOG_ERROR(k_log, "Failed to load texture '{0}' for material parameter '{1}'", path, name);
            return;
        }

        std::memcpy(dest, &texture->bindless_index, sizeof(texture->bindless_index));
        res.textures.push_back(std::move(texture));
    }
}

RefCountPtr<MaterialResource> phx::resources::CreateMaterialResource(MemoryBuffer&& file_bytes)
{
    if (file_bytes.Size() < sizeof(ResourceFileHeader))
    {
        PHX_LOG_ERROR(k_log, "Material file too small to contain a header ({0} bytes)", file_bytes.Size());
        return nullptr;
    }

    const auto* header = reinterpret_cast<const ResourceFileHeader*>(file_bytes.Data());
    if (header->magic != kMaterialFileMagic)
    {
        PHX_LOG_ERROR(k_log, "Material file has the wrong magic number");
        return nullptr;
    }

    if (header->version != kMaterialFileVersion)
    {
        PHX_LOG_ERROR(k_log, "Material file version mismatch (file={0}, expected={1})", header->version, kMaterialFileVersion);
        return nullptr;
    }

    const size_t chunk_table_offset = sizeof(ResourceFileHeader);
    const size_t chunk_table_bytes  = sizeof(ChunkEntry) * static_cast<size_t>(header->chunk_count);
    if (chunk_table_offset + chunk_table_bytes > file_bytes.Size())
    {
        PHX_LOG_ERROR(k_log, "Material file chunk table is out of bounds");
        return nullptr;
    }

    const auto* chunks = reinterpret_cast<const ChunkEntry*>(file_bytes.Data() + chunk_table_offset);
    const ChunkEntry* cpu_chunk = FindChunk(chunks, header->chunk_count, kMaterialChunkType_Cpu);
    if (!cpu_chunk)
    {
        PHX_LOG_ERROR(k_log, "Material file is missing its CPU chunk");
        return nullptr;
    }

    if (static_cast<size_t>(cpu_chunk->offset) + cpu_chunk->size > file_bytes.Size())
    {
        PHX_LOG_ERROR(k_log, "Material file chunk is out of bounds");
        return nullptr;
    }

    if (cpu_chunk->size < sizeof(MaterialResource::CpuData))
    {
        PHX_LOG_ERROR(k_log, "Material file CPU chunk is too small");
        return nullptr;
    }

    const byte* chunk_begin = file_bytes.Data() + cpu_chunk->offset;
    const auto* cpu_data    = reinterpret_cast<const MaterialResource::CpuData*>(chunk_begin);

    const MaterialParam* params   = cpu_data->params.Get();
    const size_t params_offset    = reinterpret_cast<uptr>(params) - reinterpret_cast<uptr>(chunk_begin);
    const size_t params_byte_size = sizeof(MaterialParam) * static_cast<size_t>(cpu_data->param_count);
    if (params_offset + params_byte_size > cpu_chunk->size)
    {
        PHX_LOG_ERROR(k_log, "Material file parameters are out of bounds");
        return nullptr;
    }

    const char* archetype = GetString(header, file_bytes.Data(), cpu_data->archetype_name_offset);
    if (std::strcmp(archetype, "standard_pbr") != 0)
        PHX_LOG_WARN(k_log, "Unknown material archetype '{0}', loading it as 'standard_pbr'", archetype);

    RefCountPtr<MaterialResource> res = RefCountPtr<MaterialResource>::Create();
    res->gpu_data = GetStandardPbrDefaults();

    for (u32 i = 0; i < cpu_data->param_count; ++i)
        ApplyParam(header, file_bytes.Data(), params[i], *res);

    const size_t cpu_chunk_offset = cpu_chunk->offset;
    res->cpu_data_buffer = std::move(file_bytes);
    res->cpu_data         = res->cpu_data_buffer.GetView<MaterialResource::CpuData>(cpu_chunk_offset);

    res->state = Resource::State::Loaded;
    return res;
}

RefCountPtr<MaterialResource> phx::resources::LoadMaterialResource(const char* virtual_path)
{
    MemoryBuffer bytes = VFS::ReadFile(virtual_path);
    if (bytes.IsEmpty())
    {
        PHX_LOG_ERROR(k_log, "Failed to read material file '{0}'", virtual_path);
        return nullptr;
    }

    return CreateMaterialResource(std::move(bytes));
}

RefCountPtr<MaterialResource> phx::resources::LoadMaterialForDrawInfo(const MeshResource& mesh, const MeshResource::CpuData::DrawInfo& draw_info)
{
    if (draw_info.material_dependency == kInvalidDependency)
        return nullptr;

    const byte* file_base   = mesh.cpu_data_buffer.Data();
    const auto* mesh_header = reinterpret_cast<const ResourceFileHeader*>(file_base);
    const char* path        = GetDependencyPath(mesh_header, file_base, draw_info.material_dependency);
    if (*path == '\0')
        return nullptr;

    return LoadMaterialResource(path);
}
