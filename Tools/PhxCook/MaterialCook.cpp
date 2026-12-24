#include <PhxCook/MaterialCook.h>

#include <PhxEngine/Core/BinaryBuilder.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Resources/CookedPathBuilder.h>
#include <PhxEngine/Resources/MaterialFileFormat.h>
#include <PhxEngine/Resources/MaterialResource.h>
#include <PhxEngine/Resources/TextureFileFormat.h>

#include <PhxCook/Intermediate/IntermediateAssets.h>
#include <PhxCook/ResourceFileBuilder.h>

#include <algorithm>
#include <cstring>
#include <vector>

using namespace phx;
using namespace phx::cook;

namespace
{
    using CpuData = resources::MaterialResource::CpuData;
    using resources::MaterialParam;
    using resources::MaterialParamType;

    // Names match the fields of renderer::MaterialData.
    std::vector<MaterialParam> BuildParams(
        const IntermediateMaterial& material,
        const IntermediateAssets&   assets,
        const std::string&          source_name,
        ResourceFileBuilder&        file)
    {
        std::vector<MaterialParam> params;

        // value is a float, or an hlslpp vector with the type's component count.
        const auto add_value = [&](const char* name, MaterialParamType type, const auto& value, size_t component_count)
        {
            MaterialParam& param = params.emplace_back();
            param.name_offset = file.AddString(name);
            param.type        = type;
            std::memcpy(param.value, &value, component_count * sizeof(float));
        };

        const auto add_texture = [&](const char* name, u32 texture_index)
        {
            if (texture_index == IntermediateMaterial::kInvalidTextureIndex)
                return;

            PHX_ASSERT(texture_index < assets.textures.size());
            const std::string path = resources::CookedTexturePath(source_name, assets.textures[texture_index].name);

            MaterialParam& param = params.emplace_back();
            param.name_offset = file.AddString(name);
            param.type        = MaterialParamType::Texture;
            param.dependency  = file.AddDependency(resources::kTextureFileMagic, path);
        };

        add_value("base_colour_factor", MaterialParamType::Float4, material.base_color_factor,  4);
        add_value("emissive_factor",    MaterialParamType::Float3, material.emissive_factor,    3);
        add_value("metallic_factor",    MaterialParamType::Float,  material.metallic_factor,    1);
        add_value("roughness_factor",   MaterialParamType::Float,  material.roughness_factor,   1);
        add_value("normal_scale",       MaterialParamType::Float,  material.normal_scale,       1);
        add_value("occlusion_strength", MaterialParamType::Float,  material.occlusion_strength, 1);
        add_value("alpha_cutoff",       MaterialParamType::Float,  material.alpha_cutoff,       1);

        add_texture("base_colour_texture",        material.base_color_texture);
        add_texture("normal_texture",             material.normal_texture);
        add_texture("metallic_roughness_texture", material.metallic_roughness_texture);
        add_texture("occlusion_texture",          material.occlusion_texture);
        add_texture("emissive_texture",           material.emissive_texture);

        return params;
    }

    MemoryBuffer BuildCpuChunk(const IntermediateMaterial& material, u32 archetype_name_offset, const std::vector<MaterialParam>& params)
    {
        // -- Reserve ---
        BinaryBuilder builder;
        const OffsetHandle cpu_data_offset = builder.Reserve<CpuData>();
        const OffsetHandle params_offset   = builder.ReserveArray<MaterialParam>(params.size());

        // -- Place ---
        builder.Commit();

        auto* out_params = builder.PlaceType<MaterialParam>(params_offset);
        std::copy(params.begin(), params.end(), out_params);

        auto* cpu_data = builder.PlaceType<CpuData>(cpu_data_offset);
        cpu_data->archetype_name_offset = archetype_name_offset;
        cpu_data->domain                = material.domain;
        cpu_data->double_sided          = material.double_sided ? 1 : 0;
        cpu_data->param_count           = static_cast<u32>(params.size());
        cpu_data->params.Set(out_params);

        return builder.Finalize();
    }
}

Result<MemoryBuffer> phx::cook::CookMaterial(const IntermediateMaterial& material, const IntermediateAssets& assets, const std::string& source_name)
{
    ResourceFileBuilder file(resources::kMaterialFileMagic, resources::kMaterialFileVersion, assets.source_hash);

    const u32 archetype_name_offset = file.AddString(material.archetype);
    const std::vector<MaterialParam> params = BuildParams(material, assets, source_name, file);
    file.AddChunk(resources::kMaterialChunkType_Cpu, BuildCpuChunk(material, archetype_name_offset, params));

    Result<MemoryBuffer> bytes = file.Build();
    if (bytes.HasError())
        PHX_LOG_ERROR(Log::Channels::App, "Material '{0}': could not build the cooked file", material.name);

    return bytes;
}
