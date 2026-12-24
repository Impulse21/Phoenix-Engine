#include <PhxCook/Importers/GltfKitImporter.h>

#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/Span.h>
#include <PhxEngine/Platform/IO.h>
#include <PhxEngine/Resources/ResourceFileFormat.h>

#include <cgltf.h>
#include <stb_image.h>

#include <atomic>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

using namespace phx;
using namespace phx::cook;

namespace
{
    // The materials and images the kit's pieces use, in the order they are first
    // seen. An entry's position is its index in IntermediateKit. The maps only
    // look that index up and are never iterated, so the output order is the same
    // on every run.
    struct KitSources
    {
        std::vector<const cgltf_material*>             materials;
        std::unordered_map<const cgltf_material*, u32> material_indices;

        std::vector<const cgltf_image*>                images;
        std::vector<TextureRole>                       image_roles; // Parallel to images
        std::unordered_map<const cgltf_image*, u32>    image_indices;
    };

    MemoryBuffer ReadOsFile(const char* path)
    {
        const Result<platform::PlatformFileAttributes> attributes = platform::GetFileAttr(path);
        if (attributes.HasError())
            return {};

        Result<platform::PlatformFileHandle> file = platform::OpenFile(path, platform::FileMode::Read | platform::FileMode::Binary);
        if (file.HasError())
            return {};

        MemoryBuffer buffer(attributes->size);
        const size_t bytes_read = platform::ReadFile(*file, buffer.Data(), buffer.Size());
        platform::CloseFile(*file);

        if (bytes_read != buffer.Size())
            return {};

        return buffer;
    }

    // -- Materials ---

    // When materials use one image for different roles, the highest priority wins.
    // Same order as the engine's GltfImporter.
    int RolePriority(TextureRole role)
    {
        switch (role)
        {
            case TextureRole::Normal:            
                return 4;
            case TextureRole::MetallicRoughness: 
                return 3;
            case TextureRole::Occlusion:         
                return 2;
            case TextureRole::BaseColor:
            case TextureRole::Emissive:          
                return 1;
            default:                             
                return 0;
        }
    }

    // Leaves out_index alone when the material has no texture in this slot.
    bool ImportTextureView(
        const cgltf_texture_view& view,
        TextureRole               role,
        const std::string&        material_name,
        KitSources&               sources,
        u32&                      out_index)
    {
        if (!view.texture)
            return true;

        const cgltf_image* image = view.texture->image;
        if (!image)
        {
            PHX_LOG_ERROR(Log::Channels::App, "Material '{0}': a texture has no PNG or JPEG image", material_name);
            return false;
        }

        const cgltf_int texcoord = view.has_transform && view.transform.has_texcoord
            ? view.transform.texcoord
            : view.texcoord;
        if (texcoord != 0)
            PHX_LOG_WARN(Log::Channels::App, "Material '{0}': a texture uses TEXCOORD_{1}, but only TEXCOORD_0 is supported", material_name, texcoord);
        if (view.has_transform)
            PHX_LOG_WARN(Log::Channels::App, "Material '{0}': texture transforms are not supported and are ignored", material_name);

        const auto [itr, inserted] = sources.image_indices.try_emplace(image, static_cast<u32>(sources.images.size()));
        if (inserted)
        {
            sources.images.push_back(image);
            sources.image_roles.push_back(role);
        }
        else if (RolePriority(role) > RolePriority(sources.image_roles[itr->second]))
        {
            sources.image_roles[itr->second] = role;
        }

        out_index = itr->second;
        return true;
    }

    // Also adds the images the material uses to sources.
    bool ImportMaterial(const cgltf_data& gltf_data, const cgltf_material& mtl, KitSources& sources, IntermediateMaterial& out)
    {
        out.name = mtl.name
            ? mtl.name
            : "Material_" + std::to_string(cgltf_material_index(&gltf_data, &mtl));

        switch (mtl.alpha_mode)
        {
            case cgltf_alpha_mode_blend: 
                out.domain = MaterialDomain::Transparent; 
                break;
            case cgltf_alpha_mode_mask:  
                out.domain = MaterialDomain::Masked;      
                break;
            default:                     
                out.domain = MaterialDomain::Opaque;
                break;
        }
        out.double_sided = mtl.double_sided;
        out.alpha_cutoff = mtl.alpha_cutoff;

        bool ok = true;

        if (mtl.has_pbr_metallic_roughness)
        {
            const cgltf_pbr_metallic_roughness& pbr = mtl.pbr_metallic_roughness;
            out.base_color_factor = hlslpp::float4(
                pbr.base_color_factor[0], pbr.base_color_factor[1],
                pbr.base_color_factor[2], pbr.base_color_factor[3]);
            out.metallic_factor  = pbr.metallic_factor;
            out.roughness_factor = pbr.roughness_factor;

            ok = ImportTextureView(pbr.base_color_texture, TextureRole::BaseColor, out.name, sources, out.base_color_texture) && ok;
            ok = ImportTextureView(pbr.metallic_roughness_texture, TextureRole::MetallicRoughness, out.name, sources, out.metallic_roughness_texture) && ok;
        }
        else if (mtl.has_pbr_specular_glossiness)
        {
            PHX_LOG_WARN(Log::Channels::App, "Material '{0}': specular-glossiness is not supported, using default PBR values", out.name);
        }

        // KHR_materials_emissive_strength is a plain multiplier on the factor.
        const float emissive_strength = mtl.has_emissive_strength ? mtl.emissive_strength.emissive_strength : 1.0f;
        out.emissive_factor = hlslpp::float3(
            mtl.emissive_factor[0] * emissive_strength,
            mtl.emissive_factor[1] * emissive_strength,
            mtl.emissive_factor[2] * emissive_strength);

        ok = ImportTextureView(mtl.normal_texture, TextureRole::Normal, out.name, sources, out.normal_texture) && ok;
        ok = ImportTextureView(mtl.occlusion_texture, TextureRole::Occlusion, out.name, sources, out.occlusion_texture) && ok;
        ok = ImportTextureView(mtl.emissive_texture, TextureRole::Emissive, out.name, sources, out.emissive_texture) && ok;

        // cgltf stores occlusionTexture.strength in scale as well.
        if (mtl.normal_texture.texture)
            out.normal_scale = mtl.normal_texture.scale;
        if (mtl.occlusion_texture.texture)
            out.occlusion_strength = mtl.occlusion_texture.scale;

        return ok;
    }

    // -- Textures ---

    // Called from job threads: only write to out.
    bool ImportTexture(const cgltf_data& gltf_data, const cgltf_image& image, TextureRole role, IntermediateTexture& out)
    {
        out.name = image.name
            ? image.name
            : "Texture_" + std::to_string(cgltf_image_index(&gltf_data, &image));
        out.role = role;

        const u8* encoded = image.buffer_view ? cgltf_buffer_view_data(image.buffer_view) : nullptr;
        if (!encoded)
        {
            PHX_LOG_ERROR(Log::Channels::App, "Texture '{0}': only images embedded in the glb are supported", out.name);
            return false;
        }

        constexpr int kChannels = 4;
        int width = 0, height = 0, channels_in_file = 0;
        stbi_uc* pixels = stbi_load_from_memory(
            encoded, static_cast<int>(image.buffer_view->size),
            &width, &height, &channels_in_file, kChannels);
        if (!pixels)
        {
            PHX_LOG_ERROR(Log::Channels::App, "Texture '{0}': failed to decode: {1}", out.name, stbi_failure_reason());
            return false;
        }

        out.pixel_data = MemoryBuffer(static_cast<size_t>(width) * static_cast<size_t>(height) * kChannels);
        std::memcpy(out.pixel_data.Data(), pixels, out.pixel_data.Size());
        stbi_image_free(pixels);

        // Only the top mip exists here. mip_offsets stays empty until the texture
        // cook builds the chain, as in the engine's ImageImporter.
        out.width  = static_cast<u32>(width);
        out.height = static_cast<u32>(height);
        out.format = rhi::Format::RGBA8_UNORM;
        return true;
    }

    // -- Meshes ---

    // Copies up to four components per vertex. Extra source components are
    // dropped (COLOR_0 may be RGBA) and normalized integers become floats.
    template <typename TVector>
    bool CopyFloats(const cgltf_accessor& accessor, std::vector<TVector>& out)
    {
        // hlslpp stores every vector in a 16 byte register.
        static_assert(sizeof(TVector) == sizeof(float) * 4);

        const size_t num_components = cgltf_num_components(accessor.type);
        if (num_components > 4)
            return false;

        std::vector<float> floats(accessor.count * num_components);
        if (cgltf_accessor_unpack_floats(&accessor, floats.data(), floats.size()) != floats.size())
            return false;

        out.resize(accessor.count);
        for (size_t i = 0; i < accessor.count; ++i)
        {
            float components[4] = {};
            std::memcpy(components, &floats[i * num_components], num_components * sizeof(float));
            std::memcpy(static_cast<void*>(&out[i]), components, sizeof(components));
        }
        return true;
    }

    bool CopyUInts(const cgltf_accessor& accessor, std::vector<hlslpp::uint4>& out)
    {
        const size_t num_components = cgltf_num_components(accessor.type);
        if (num_components > 4)
            return false;

        out.resize(accessor.count);
        for (size_t i = 0; i < accessor.count; ++i)
        {
            cgltf_uint components[4] = {};
            if (!cgltf_accessor_read_uint(&accessor, i, components, num_components))
                return false;

            out[i] = hlslpp::uint4(components[0], components[1], components[2], components[3]);
        }
        return true;
    }

    bool ImportAttribute(const cgltf_attribute& attribute, const std::string& mesh_name, IntermediateMesh::Primitive& out)
    {
        const cgltf_accessor& accessor = *attribute.data;
        const char* attribute_name = attribute.name ? attribute.name : "<unnamed>";

        bool supported = true;
        bool ok        = true;
        switch (attribute.type)
        {
            case cgltf_attribute_type_position: 
                ok = CopyFloats(accessor, out.positions);
                break;

            case cgltf_attribute_type_normal:
                ok = CopyFloats(accessor, out.normals);
                break;

            case cgltf_attribute_type_tangent:
                ok = CopyFloats(accessor, out.tangents);
                break;

            case cgltf_attribute_type_texcoord:
                if (attribute.index == 0)
                    ok = CopyFloats(accessor, out.texCoords_0);
                else if (attribute.index == 1)
                    ok = CopyFloats(accessor, out.texCoords_1);
                else
                    supported = false;
                break;

            case cgltf_attribute_type_color:
                supported = attribute.index == 0;
                if (supported)
                    ok = CopyFloats(accessor, out.colour);
                break;

            case cgltf_attribute_type_joints:
                supported = attribute.index == 0;
                if (supported)
                    ok = CopyUInts(accessor, out.joints_0);
                break;

            case cgltf_attribute_type_weights:
                supported = attribute.index == 0;
                if (supported)
                    ok = CopyFloats(accessor, out.weights_0);
                break;

            default:
                supported = false;
                break;
        }

        if (!supported)
            PHX_LOG_WARN(Log::Channels::App, "Piece '{0}': ignoring unsupported attribute {1}", mesh_name, attribute_name);
        if (!ok)
            PHX_LOG_ERROR(Log::Channels::App, "Piece '{0}': could not read attribute {1}", mesh_name, attribute_name);

        return ok;
    }

    bool ImportPrimitive(
        const cgltf_primitive&       gltf_prim,
        const std::string&           mesh_name,
        const KitSources&            sources,
        Span<IntermediateMaterial>   materials,
        IntermediateMesh::Primitive& out)
    {
        if (gltf_prim.type != cgltf_primitive_type_triangles)
        {
            PHX_LOG_ERROR(Log::Channels::App, "Piece '{0}': only triangle lists are supported", mesh_name);
            return false;
        }

        if (gltf_prim.has_draco_mesh_compression)
        {
            PHX_LOG_ERROR(Log::Channels::App, "Piece '{0}': Draco compression is not supported", mesh_name);
            return false;
        }

        for (const cgltf_attribute& attribute : Span<cgltf_attribute>(gltf_prim.attributes, gltf_prim.attributes_count))
        {
            if (!ImportAttribute(attribute, mesh_name, out))
                return false;
        }

        if (out.positions.empty() || out.normals.empty())
        {
            PHX_LOG_ERROR(Log::Channels::App, "Piece '{0}': has no {1}", mesh_name, out.positions.empty() ? "positions" : "normals");
            return false;
        }

        if (gltf_prim.indices)
        {
            out.indices.resize(gltf_prim.indices->count);
            if (cgltf_accessor_unpack_indices(gltf_prim.indices, out.indices.data(), sizeof(u32), out.indices.size()) != out.indices.size())
            {
                PHX_LOG_ERROR(Log::Channels::App, "Piece '{0}': could not read indices", mesh_name);
                return false;
            }
        }
        else
        {
            out.indices.resize(out.positions.size());
            for (size_t i = 0; i < out.indices.size(); ++i)
                out.indices[i] = static_cast<u32>(i);
        }

        if (out.indices.empty() || out.indices.size() % 3 != 0)
        {
            PHX_LOG_ERROR(Log::Channels::App, "Piece '{0}': {1} indices is not a whole number of triangles", mesh_name, out.indices.size());
            return false;
        }

        if (!gltf_prim.material)
        {
            PHX_LOG_WARN(Log::Channels::App, "Piece '{0}': has a primitive with no material", mesh_name);
            out.material_index = IntermediateMesh::kInvalidMaterialIndex;
            return true;
        }

        const u32 material_index = sources.material_indices.at(gltf_prim.material);
        const IntermediateMaterial& material = materials[material_index];

        u32 pso_flags = 0;
        if (material.domain == MaterialDomain::Transparent)
            pso_flags |= PSOFlags::kAlphaBlend;
        if (material.domain == MaterialDomain::Masked)
            pso_flags |= PSOFlags::kAlphaTest;
        if (material.double_sided)
            pso_flags |= PSOFlags::kTwoSided;

        out.material_name  = material.name;
        out.material_index = material_index;
        out.pso_flags      = pso_flags;
        return true;
    }

    // Called from job threads: only write to out.
    bool ImportMesh(const cgltf_mesh& mesh, const KitSources& sources, Span<IntermediateMaterial> materials, IntermediateMesh& out)
    {
        if (mesh.primitives_count == 0)
        {
            PHX_LOG_ERROR(Log::Channels::App, "Piece '{0}': mesh is empty", out.name);
            return false;
        }

        out.primitives.resize(mesh.primitives_count);
        for (size_t i = 0; i < mesh.primitives_count; ++i)
        {
            if (!ImportPrimitive(mesh.primitives[i], out.name, sources, materials, out.primitives[i]))
                return false;
        }
        return true;
    }
}

Result<IntermediateKit> phx::cook::GltfKitImporter::ImportKit(const char* glb_path, const KitManifest& kit_manifest)
{
    MemoryBuffer source = ReadOsFile(glb_path);
    if (source.IsEmpty())
    {
        PHX_LOG_ERROR(Log::Channels::App, "Could not read glTF file '{0}'", glb_path);
        return Unexpected(ResultError::NotFound);
    }

    cgltf_options options = {
#if false
        .file = {
            .read = &CgltfReadFile,
            .release = &CgltfReleaseFile,
        }
#endif
    };

    cgltf_data*  gltf_data = nullptr;
    cgltf_result result    = cgltf_parse(&options, source.Data(), source.Size(), &gltf_data);
    if (result != cgltf_result_success)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Couldn't parse glTF file '{0}'", glb_path);
        return Unexpected(ResultError::Failure);
    }

    result = cgltf_load_buffers(&options, gltf_data, glb_path);
    if (result != cgltf_result_success)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Couldn't load glTF file '{0}'", glb_path);
        cgltf_free(gltf_data);
        return Unexpected(ResultError::Failure);
    }

    // Checks accessor bounds, attribute counts and index ranges, so the import
    // code below can read them without checking again.
    result = cgltf_validate(gltf_data);
    if (result != cgltf_result_success)
    {
        PHX_LOG_ERROR(Log::Channels::App, "glTF file '{0}' is invalid", glb_path);
        cgltf_free(gltf_data);
        return Unexpected(ResultError::Failure);
    }

    GltfKitImporter importer(std::move(source), gltf_data);
    return importer.Import(kit_manifest);
}

phx::cook::GltfKitImporter::GltfKitImporter(MemoryBuffer source, cgltf_data* gltf_data) noexcept
    : m_source(std::move(source))
    , m_gltf_data(gltf_data)
{
}

phx::cook::GltfKitImporter::~GltfKitImporter()
{
    if (m_gltf_data)
    {
        cgltf_free(m_gltf_data);
    }
}


Result<IntermediateKit> phx::cook::GltfKitImporter::Import(const KitManifest& kit_manifest)
{
    std::unordered_map<std::string, cgltf_mesh*> mesh_map;
    
    // -- Collect a map of meshes by node name for cross reference with manifest ---
    for (cgltf_size i = 0; i < m_gltf_data->nodes_count; ++i)
    {
        cgltf_node& node = m_gltf_data->nodes[i];
        if (node.mesh && node.name != nullptr)
        {
            mesh_map[node.name] = node.mesh;
        }
    }

    // -- Collect the cgltf meshes ---
    std::vector<cgltf_mesh*> meshes_to_import;
    meshes_to_import.reserve(kit_manifest.pieces.size());

    bool missing_meshes = false;
    for (auto& piece : kit_manifest.pieces)
    {
        auto itr = mesh_map.find(piece.name);
        if (itr != mesh_map.end())
        {
            meshes_to_import.push_back(itr->second);
        }
        else
        {
            PHX_LOG_ERROR(Log::Channels::App, "Could not find mesh for piece '{0}'", piece.name.c_str());
            missing_meshes = true;
        }
    }

    if (missing_meshes)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Missing meshes for kit '{0}'", kit_manifest.name);
        return Unexpected(ResultError::Failure);
    }

    // -- Collect the materials in use, in manifest order ---
    KitSources sources;
    for (const cgltf_mesh* mesh : meshes_to_import)
    {
        for (cgltf_size i = 0; i < mesh->primitives_count; ++i)
        {
            const cgltf_material* mtl = mesh->primitives[i].material;
            if (mtl && sources.material_indices.try_emplace(mtl, static_cast<u32>(sources.materials.size())).second)
                sources.materials.push_back(mtl);
        }
    }

    if (sources.materials.size() > IntermediateMesh::kInvalidMaterialIndex)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Kit '{0}' uses {1} materials, the limit is {2}",
            kit_manifest.name, sources.materials.size(), IntermediateMesh::kInvalidMaterialIndex);
        return Unexpected(ResultError::Failure);
    }

    IntermediateKit kit;
    kit.source_hash = resources::HashBytes(m_source.Data(), m_source.Size());

    // -- Import materials. Serial, because this also collects the images in use ---
    bool materials_ok = true;
    kit.materials.resize(sources.materials.size());
    for (size_t i = 0; i < sources.materials.size(); ++i)
        materials_ok = ImportMaterial(*m_gltf_data, *sources.materials[i], sources, kit.materials[i]) && materials_ok;

    if (!materials_ok)
        return Unexpected(ResultError::Failure);

    // -- Import textures and meshes together, neither needs the other ---
    // Each job writes only to its own element, so size both vectors up front.
    kit.textures.resize(sources.images.size());
    kit.meshes.resize(meshes_to_import.size());

    std::atomic_bool import_failed = false;

    // Dispatch keeps references to these, so they must outlive the Wait below.
    const auto import_texture = [&](const Jobs::DispatchId& id)
    {
        const u32 i = id.global_index;
        if (!ImportTexture(*m_gltf_data, *sources.images[i], sources.image_roles[i], kit.textures[i]))
            import_failed = true;
    };

    const auto import_mesh = [&](const Jobs::DispatchId& id)
    {
        const u32 i = id.global_index;

        // The piece name is the permanent ID, not the glTF mesh name.
        kit.meshes[i].name = kit_manifest.pieces[i].name;
        if (!ImportMesh(*meshes_to_import[i], sources, kit.materials, kit.meshes[i]))
            import_failed = true;
    };

    // Textures first, they are the longest jobs.
    Jobs::Barrier barrier;
    Jobs::Dispatch(import_texture, static_cast<u32>(kit.textures.size()), 1, barrier);
    Jobs::Dispatch(import_mesh, static_cast<u32>(kit.meshes.size()), 1, barrier);
    Jobs::Wait(barrier);

    if (import_failed)
        return Unexpected(ResultError::Failure);

    PHX_LOG_INFO(Log::Channels::App, "Imported kit '{0}': {1} meshes, {2} materials, {3} textures",
        kit_manifest.name, kit.meshes.size(), kit.materials.size(), kit.textures.size());

    return kit;
}
