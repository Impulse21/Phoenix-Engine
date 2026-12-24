#include <PhxCook/TextureCook.h>

#include <PhxEngine/Core/BinaryBuilder.h>
#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Resources/TextureFileFormat.h>
#include <PhxEngine/Resources/TextureResource.h>

#include <PhxCook/Intermediate/IntermediateTexture.h>
#include <PhxCook/ResourceFileBuilder.h>

#include <bc7enc.h>
#include <rgbcx.h>
#include <stb_image_resize2.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

using namespace phx;
using namespace phx::cook;

namespace
{
    using CpuData = resources::TextureResource::CpuData;

    struct MipSurface
    {
        std::vector<u8> pixels; // RGBA8
        u32             width  = 0;
        u32             height = 0;
    };

    void EnsureEncodersInitialized()
    {
        static std::once_flag flag;
        std::call_once(flag, []()
        {
            bc7enc_compress_block_init();
            rgbcx::init();
        });
    }

    rhi::Format PickFormat(const IntermediateTexture& texture)
    {
        switch (texture.role)
        {
            case TextureRole::BaseColor:
            case TextureRole::Emissive:          return rhi::Format::BC7_UNORM_SRGB;
            case TextureRole::Normal:            return rhi::Format::BC5_UNORM; // XY, the shader rebuilds Z
            case TextureRole::MetallicRoughness: return rhi::Format::BC7_UNORM;
            case TextureRole::Occlusion:         return rhi::Format::BC4_UNORM; // Red only
            default:
                PHX_LOG_WARN(Log::Channels::App, "Texture '{0}': unknown role, using BC7_UNORM_SRGB", texture.name);
                return rhi::Format::BC7_UNORM_SRGB;
        }
    }

    // Largest first, down to 1x1.
    std::vector<MipSurface> BuildMipChain(const IntermediateTexture& texture, bool is_srgb)
    {
        const auto* base_pixels = reinterpret_cast<const u8*>(texture.pixel_data.Data());

        std::vector<MipSurface> chain;
        chain.push_back({
            std::vector<u8>(base_pixels, base_pixels + texture.pixel_data.Size()),
            texture.width, texture.height });

        while (chain.back().width > 1 || chain.back().height > 1)
        {
            const MipSurface& prev = chain.back();

            MipSurface next;
            next.width  = std::max(1u, prev.width / 2);
            next.height = std::max(1u, prev.height / 2);
            next.pixels.resize(static_cast<size_t>(next.width) * next.height * 4);

            // The sRGB version filters in linear space.
            const auto resize = is_srgb ? stbir_resize_uint8_srgb : stbir_resize_uint8_linear;
            resize(
                prev.pixels.data(), static_cast<int>(prev.width), static_cast<int>(prev.height), 0,
                next.pixels.data(), static_cast<int>(next.width), static_cast<int>(next.height), 0,
                STBIR_RGBA);

            chain.push_back(std::move(next));
        }

        return chain;
    }

    // Repeats the last row and column when the surface is not a multiple of 4.
    void GetBlock(const MipSurface& surface, u32 block_x, u32 block_y, u8 out[64])
    {
        for (u32 y = 0; y < 4; ++y)
        {
            const u32 src_y = std::min(block_y * 4 + y, surface.height - 1);
            for (u32 x = 0; x < 4; ++x)
            {
                const u32 src_x = std::min(block_x * 4 + x, surface.width - 1);
                std::memcpy(out + (y * 4 + x) * 4, &surface.pixels[(static_cast<size_t>(src_y) * surface.width + src_x) * 4], 4);
            }
        }
    }

    void EncodeSurface(const MipSurface& surface, rhi::Format format, u8* dest)
    {
        bc7enc_compress_block_params bc7_params{};
        bc7enc_compress_block_params_init(&bc7_params);
        if (!rhi::IsFormatSRGB(format))
            bc7enc_compress_block_params_init_linear_weights(&bc7_params);
        bc7_params.m_uber_level = BC7ENC_MAX_UBER_LEVEL;

        const u32 blocks_x        = (surface.width + 3) / 4;
        const u32 blocks_y        = (surface.height + 3) / 4;
        const u32 bytes_per_block = rhi::GetFormatBytesPerBlock(format);

        for (u32 by = 0; by < blocks_y; ++by)
        {
            for (u32 bx = 0; bx < blocks_x; ++bx)
            {
                u8 block[64];
                GetBlock(surface, bx, by, block);

                switch (format)
                {
                    case rhi::Format::BC7_UNORM:
                    case rhi::Format::BC7_UNORM_SRGB: bc7enc_compress_block(dest, block, &bc7_params); break;
                    case rhi::Format::BC5_UNORM:      rgbcx::encode_bc5(dest, block, 0, 1, 4);         break;
                    case rhi::Format::BC4_UNORM:      rgbcx::encode_bc4(dest, block, 4);               break;
                    default:                          PHX_ASSERT(false && "Unhandled BC format");      break;
                }
                dest += bytes_per_block;
            }
        }
    }

    // Also fills mip_info, whose offsets are into this chunk.
    MemoryBuffer BuildGpuChunk(const std::vector<MipSurface>& mips, rhi::Format format, std::vector<CpuData::MipInfo>& mip_info)
    {
        // -- Reserve ---
        BinaryBuilder builder;
        for (const MipSurface& mip : mips)
        {
            const size_t size = rhi::GetSurfaceSize(format, mip.width, mip.height);

            CpuData::MipInfo& info = mip_info.emplace_back();
            info.byte_offset = static_cast<u32>(builder.Reserve(size, 16));
            info.byte_size   = static_cast<u32>(size);
            info.width       = mip.width;
            info.height      = mip.height;
        }

        // -- Place ---
        builder.Commit();
        for (size_t i = 0; i < mips.size(); ++i)
            EncodeSurface(mips[i], format, builder.PlaceType<u8>(mip_info[i].byte_offset));

        return builder.Finalize();
    }

    MemoryBuffer BuildCpuChunk(const IntermediateTexture& texture, rhi::Format format, const std::vector<CpuData::MipInfo>& mip_info)
    {
        // -- Reserve ---
        BinaryBuilder builder;
        const OffsetHandle cpu_data_offset = builder.Reserve<CpuData>();
        const OffsetHandle mips_offset     = builder.ReserveArray<CpuData::MipInfo>(mip_info.size());

        // -- Place ---
        builder.Commit();

        auto* mips = builder.PlaceType<CpuData::MipInfo>(mips_offset);
        std::copy(mip_info.begin(), mip_info.end(), mips);

        auto* cpu_data = builder.PlaceType<CpuData>(cpu_data_offset);
        cpu_data->mips.Set(mips);
        cpu_data->mip_count    = static_cast<u32>(mip_info.size());
        cpu_data->width        = texture.width;
        cpu_data->height       = texture.height;
        cpu_data->depth        = texture.depth;
        cpu_data->array_layers = texture.array_layers;
        cpu_data->format       = static_cast<u32>(format);

        return builder.Finalize();
    }
}

Result<MemoryBuffer> phx::cook::CookTexture(const IntermediateTexture& texture, u64 source_hash)
{
    const size_t expected_size = static_cast<size_t>(texture.width) * texture.height * 4;
    if (texture.format != rhi::Format::RGBA8_UNORM || texture.depth != 1 || texture.array_layers != 1 ||
        expected_size == 0 || texture.pixel_data.Size() != expected_size)
    {
        PHX_LOG_ERROR(Log::Channels::App, "Texture '{0}': only single 2D RGBA8 images can be cooked", texture.name);
        return Unexpected(ResultError::InvalidParameter);
    }

    EnsureEncodersInitialized();

    const rhi::Format format = PickFormat(texture);
    const std::vector<MipSurface> mips = BuildMipChain(texture, rhi::IsFormatSRGB(format));

    std::vector<CpuData::MipInfo> mip_info;
    MemoryBuffer gpu_chunk = BuildGpuChunk(mips, format, mip_info);

    ResourceFileBuilder file(resources::kTextureFileMagic, resources::kTextureFileVersion, source_hash);
    file.AddChunk(resources::kTextureChunkType_Cpu, BuildCpuChunk(texture, format, mip_info));
    file.AddChunk(resources::kTextureChunkType_Gpu, std::move(gpu_chunk));

    Result<MemoryBuffer> bytes = file.Build();
    if (bytes.HasError())
        PHX_LOG_ERROR(Log::Channels::App, "Texture '{0}': cooked file is over 4 GB", texture.name);

    return bytes;
}
