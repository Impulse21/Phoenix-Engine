#include "RHIVulkan.h"

#include <PhxEngine/Core/Jobs.h>
#include <PhxEngine/Core/Thread.h>

using namespace phx;
using namespace phx::rhi;
using namespace phx::rhi::vulkan;

namespace
{
    constexpr VkAddressCommandFlagsKHR k_address_flags =
        VK_ADDRESS_COMMAND_FULLY_BOUND_BIT_KHR | VK_ADDRESS_COMMAND_STORAGE_BUFFER_USAGE_BIT_KHR;
} // namespace


namespace
{
    void BeginRenderPass(
        VkImageView rt_view, const ClearValue rt_clear,
        VkImageView ds_view, const ClearValue& ds_clear,
        const VkRect2D& rect,
        VkCommandBuffer cmd)
    {

        VkClearValue vk_rt_clear = {
            .color = {
                .float32 = {
                    rt_clear.colour[0],
                    rt_clear.colour[1],
                    rt_clear.colour[2],
                    rt_clear.colour[3] }
            }
        };

        VkRenderingAttachmentInfo color_attachment_info = {
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = rt_view,
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL, // unifiedImageLayouts — see TransitionToGeneral
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue = vk_rt_clear
        };

        const bool has_depth = ds_view != VK_NULL_HANDLE;
        VkRenderingAttachmentInfo depth_attachment_info = {
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        };

        if (has_depth)
        {
            VkClearValue vk_depth_clear = {
                .depthStencil = {
                    .depth = ds_clear.depth_stencil.depth,
                    .stencil = ds_clear.depth_stencil.stencil,
                }
            };

            depth_attachment_info.imageView = ds_view;
            depth_attachment_info.imageLayout = VK_IMAGE_LAYOUT_GENERAL; // unifiedImageLayouts
            depth_attachment_info.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depth_attachment_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            depth_attachment_info.clearValue = vk_depth_clear;
        }

        VkRenderingInfo rendering_info = {
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .renderArea = {
                .offset = {.x = 0u, .y = 0u},
                .extent = rect.extent
            },
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &color_attachment_info,
            .pDepthAttachment = has_depth ? &depth_attachment_info : nullptr,
            .pStencilAttachment = nullptr,
        };

        vkCmdBeginRendering(cmd, &rendering_info);

        // Pipelines declare viewport/scissor as dynamic state (VK_DYNAMIC_STATE_*_WITH_COUNT),
        // so every render pass needs these set before any draw. Default to
        // covering the full render target — callers that need less can add
        // a SetViewport/SetScissor call later.
        VkViewport viewport = {
            .x = 0.0f, .y = 0.0f,
            .width = static_cast<float>(rect.extent.width),
            .height = static_cast<float>(rect.extent.height),
            .minDepth = 0.0f, .maxDepth = 1.0f,
        };
        vkCmdSetViewportWithCount(cmd, 1, &viewport);
        vkCmdSetScissorWithCount(cmd, 1, &rect);
    }
}



// Reuses a finished upload's pool and command buffer, or creates a new pair.
static VkCommandBuffer AcquireUploadCmdBuffer()
{
    std::scoped_lock lock(g_context.upload_mutex);

    u64 completed = 0;
    vulkan_check(
        vkGetSemaphoreCounterValue(g_context.vk_device, g_context.vk_upload_timeline_sem, &completed));

    for (UploadCmdState& upload_cmd : g_context.upload_cmds)
    {
        if (upload_cmd.is_recording || upload_cmd.ticket > completed)
            continue;

        vulkan_check(
            vkResetCommandPool(g_context.vk_device, upload_cmd.vk_cmd_pool, 0));
        upload_cmd.is_recording = true;
        return upload_cmd.vk_cmd_buffer;
    }

    UploadCmdState upload_cmd = { .is_recording = true };

    VkCommandPoolCreateInfo cmd_pool_ci = {
        .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .pNext            = nullptr,
        .flags            = 0,
        .queueFamilyIndex = g_context.queue_family_indices.async_transfer_family.value(),
    };
    vulkan_check(
        vkCreateCommandPool(g_context.vk_device, &cmd_pool_ci, nullptr, &upload_cmd.vk_cmd_pool));

    VkCommandBufferAllocateInfo cmd_alloc_info = {
        .sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .pNext              = nullptr,
        .commandPool        = upload_cmd.vk_cmd_pool,
        .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    vulkan_check(
        vkAllocateCommandBuffers(g_context.vk_device, &cmd_alloc_info, &upload_cmd.vk_cmd_buffer));

    g_context.upload_cmds.push_back(upload_cmd);
    return upload_cmd.vk_cmd_buffer;
}

CommandBuffer rhi::BeginCommandRecording(CommandQueueType type)
{
    if (type == CommandQueueType::Copy)
    {
        // Deliberately not part of frame_ctx[] — its lifecycle is driven by
        // upload ticket completion (see SubmitUpload), not BeginFrame.
        VkCommandBuffer vk_cmd_buffer = AcquireUploadCmdBuffer();

        VkCommandBufferBeginInfo cmd_buffer_bi = {
            .sType            = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .pNext            = nullptr,
            .flags            = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
            .pInheritanceInfo = nullptr,
        };
        vkBeginCommandBuffer(vk_cmd_buffer, &cmd_buffer_bi);

        return vulkan::FromVkCommandBuffer(vk_cmd_buffer);
    }

    switch (type)
    {
    case CommandQueueType::Graphics:
        break;
    case CommandQueueType::Compute:
    default:
        PHX_LOG_ERROR(Log::Channels::RHI, "Unsupported command Queue");
        return {};
    }

    FrameContext& frame_ctx = g_context.GetCurrentFrameCtx();

    const u32 thread_slot = Jobs::GetCurrentThreadSlot();
    PHX_ASSERT(thread_slot < frame_ctx.thread_cmd_state.size() && "Jobs worker count grew after RHI::Initialize()");
    ThreadCmdState& thread_state = frame_ctx.thread_cmd_state[thread_slot];

    if (thread_state.cmd_in_use == k_max_raw_per_frame)
    {
        PHX_LOG_ERROR(Log::Channels::RHI, "Ran out of internal command buffers");
        PHX_ASSERT(false);

        return {};
    }

    VkCommandBuffer& vk_cmd_buffer = thread_state.vk_cmd_buffers[thread_state.cmd_in_use++];
    if (vk_cmd_buffer == VK_NULL_HANDLE)
    {
        VkCommandBufferAllocateInfo cmd_alloc_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .pNext = nullptr,
            .commandPool = thread_state.vk_cmd_buffer_pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };

        vulkan_check(
            vkAllocateCommandBuffers(g_context.vk_device, &cmd_alloc_info, &vk_cmd_buffer));
    }

    VkCommandBufferBeginInfo cmd_buffer_bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        .pInheritanceInfo = nullptr
    };

    vkBeginCommandBuffer(vk_cmd_buffer, &cmd_buffer_bi);

    return vulkan::FromVkCommandBuffer(vk_cmd_buffer);
}

void rhi::CmdSetDescriptorHeaps(CommandBuffer cmd, GpuRange texture_heap, GpuRange sampler_heap)
{
    PHX_ASSERT(cmd.IsValid());
    PHX_ASSERT(texture_heap.gpu);
    PHX_ASSERT(sampler_heap.gpu);

    VkCommandBuffer vk_cmd = vulkan::ToVkCommandBuffer(cmd);
    const VkPhysicalDeviceDescriptorHeapPropertiesEXT& heap_properties = 
        g_context.vk_physical_device_heap_properties;

    const vulkan::DescriptorHeapReservedRange resource_reserved =
        vulkan::GetDescriptorHeapReservedRange(heap_properties, true, texture_heap.size);

    const VkBindHeapInfoEXT resource_bind_info = {
        .sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT,
        .heapRange = {
            .address = ToVkDeviceAddress(texture_heap),
            .size    = resource_reserved.offset + resource_reserved.size,
        },
        .reservedRangeOffset = resource_reserved.offset,
        .reservedRangeSize   = resource_reserved.size,
    };

    vkCmdBindResourceHeapEXT(vk_cmd, &resource_bind_info);

    const vulkan::DescriptorHeapReservedRange sampler_reserved =
        vulkan::GetDescriptorHeapReservedRange(heap_properties, false, sampler_heap.size);

    const VkBindHeapInfoEXT sampler_bind_info = {
        .sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT,
        .heapRange = {
            .address = ToVkDeviceAddress(sampler_heap),
            .size    = sampler_reserved.offset + sampler_reserved.size,
        },
        .reservedRangeOffset = sampler_reserved.offset,
        .reservedRangeSize   = sampler_reserved.size,
    };
    
    vkCmdBindSamplerHeapEXT(vk_cmd, &sampler_bind_info);
}

void rhi::CmdBeginRenderPass(
        CommandBuffer cmd,
        TextureHandle texture,
        const ClearValue& clear,
        TextureHandle depth_texture,
        const ClearValue& depth_clear_value)
{
    PHX_ASSERT(cmd.IsValid());
    VkCommandBuffer vk_cmd = vulkan::ToVkCommandBuffer(cmd);

    vulkan::VulkanTexture* render_target = g_context.pool_textures.Get(texture);
    PHX_ASSERT(render_target);

    if (!render_target->layout_initialized)
    {
        TransitionToGeneral(vk_cmd, render_target->vk_image,
            GetAspectFlags(render_target->vk_format), VK_IMAGE_LAYOUT_UNDEFINED);
        render_target->layout_initialized = true;
    }

    VkImageView ds_view = VK_NULL_HANDLE;
    if (depth_texture.IsValid())
    {
        vulkan::VulkanTexture* depth_target = g_context.pool_textures.Get(depth_texture);
        ds_view = depth_target->vk_view_dsv;

        if (!depth_target->layout_initialized)
        {
            TransitionToGeneral(vk_cmd, depth_target->vk_image,
                GetAspectFlags(depth_target->vk_format), VK_IMAGE_LAYOUT_UNDEFINED);
            depth_target->layout_initialized = true;
        }
    }

    VkRect2D rect = {
        .extent = {
            .width = render_target->width,
            .height = render_target->height
        }
    };

    ::BeginRenderPass(
        render_target->vk_view_rtv, clear,
        ds_view, depth_clear_value,
        rect,
        vk_cmd);
}

void rhi::CmdBeginRenderPass(CommandBuffer cmd, const ClearValue& clear)
{
    CmdBeginRenderPass(cmd, clear, {}, {});
}

void rhi::CmdBeginRenderPass(
    CommandBuffer cmd,
    const ClearValue& clear,
    TextureHandle depth_texture,
    const ClearValue& depth_clear_value)
{
    PHX_ASSERT(cmd.IsValid());
    VkCommandBuffer vk_cmd = vulkan::ToVkCommandBuffer(cmd);

    ViewportImpl* viewport_impl = &g_context.viewport;
    const u32 image_index = viewport_impl->curr_image_index;
    const VkImageLayout old_layout = viewport_impl->vk_image_layout_initialized[image_index]
        ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
        : VK_IMAGE_LAYOUT_UNDEFINED;

    // Same stage SubmitAndPresent waits on the acquire semaphore with, so the
    // transition can't start before the image has been acquired.
    TransitionToGeneral(
        vk_cmd,
        viewport_impl->GetCurrentImage(),
        VK_IMAGE_ASPECT_COLOR_BIT,
        old_layout,
        1,
        1,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);
    viewport_impl->vk_image_layout_initialized[image_index] = true;

    VkImageView ds_view = VK_NULL_HANDLE;
    if (depth_texture.IsValid())
    {
        VulkanTexture* depth_target = g_context.pool_textures.Get(depth_texture);
        PHX_ASSERT(depth_target);
        ds_view = depth_target->vk_view_dsv;

        if (!depth_target->layout_initialized)
        {
            TransitionToGeneral(vk_cmd, depth_target->vk_image,
                GetAspectFlags(depth_target->vk_format), VK_IMAGE_LAYOUT_UNDEFINED);
            depth_target->layout_initialized = true;
        }
    }

    VkRect2D rect = {
        .extent = {
            .width = viewport_impl->width,
            .height = viewport_impl->height
        }
    };

    ::BeginRenderPass(
        viewport_impl->GetCurrentImageView(), clear,
        ds_view, depth_clear_value,
        rect,
        vk_cmd);
}

void rhi::CmdEndRenderPass(CommandBuffer cmd)
{
    PHX_ASSERT(cmd.IsValid());
    vkCmdEndRendering(vulkan::ToVkCommandBuffer(cmd));
}

void rhi::CmdBindPipelineState(CommandBuffer cmd, PipelineStateHandle pipeline)
{
    PHX_ASSERT(cmd.IsValid());
    VkCommandBuffer vk_cmd = vulkan::ToVkCommandBuffer(cmd);

    vulkan::VulkanPipelineState* pipeline_impl = g_context.pool_pipeline_states.Get(pipeline);
    PHX_ASSERT(pipeline_impl);

    vkCmdBindPipeline(vk_cmd, pipeline_impl->bind_point, pipeline_impl->vk_pipeline);
    
    if (!pipeline_impl->is_mesh_pipeline)
        vkCmdSetPrimitiveTopology(vk_cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    vkCmdSetCullMode(vk_cmd, vulkan::ToVkCullMode(pipeline_impl->cull_mode));
    vkCmdSetFrontFace(vk_cmd, pipeline_impl->front_counter_clockwise ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE);
    vkCmdSetDepthTestEnable(vk_cmd, pipeline_impl->depth_test_enable);
    vkCmdSetDepthWriteEnable(vk_cmd, pipeline_impl->depth_write_enable);
    vkCmdSetDepthCompareOp(vk_cmd, vulkan::ConvertComparisonFunc(pipeline_impl->depth_compare_op));
    vkCmdSetDepthBias(vk_cmd, 0.0f, 0.0f, 0.0f);
    vkCmdSetStencilTestEnable(vk_cmd, VK_FALSE);
    vkCmdSetStencilOp(vk_cmd, VK_STENCIL_FACE_FRONT_AND_BACK,
        VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS);

    // Optional (Extended Dynamic State 3) — see CreatePipelineState; when
    // unavailable, the pipeline's fill_mode was already baked in statically.
    if (EnumHasAnyFlags(g_context.capabilities.features, DeviceFeatures::ExtendedState3))
        vkCmdSetPolygonModeEXT(vk_cmd, vulkan::ToVkPolygonMode(pipeline_impl->fill_mode));
}

void rhi::CmdSetPushConstants(CommandBuffer cmd, const void* root, u32 size)
{
    PHX_ASSERT(cmd.IsValid());

    const VkPushDataInfoEXT push_data_info = {
        .sType  = VK_STRUCTURE_TYPE_PUSH_DATA_INFO_EXT,
        .offset = 0,
        .data   = { .address = &root, .size = size },
    };

    vkCmdPushDataEXT(vulkan::ToVkCommandBuffer(cmd), &push_data_info);
}

void rhi::CmdDraw(
    CommandBuffer cmd,
    const void* root,
    u32 vertex_count,
    u32 instance_count,
    u32 first_vertex,
    u32 first_instance)
{
    if (root)
    {
        PHX_ASSERT((reinterpret_cast<uptr>(root) & 15u) == 0);
        rhi::CmdSetPushConstants(cmd, root, sizeof(root));
    }

    PHX_ASSERT(cmd.IsValid());
    vkCmdDraw(vulkan::ToVkCommandBuffer(cmd), vertex_count, instance_count, first_vertex, first_instance);
}

void phx::rhi::CmdDrawIndex(
    CommandBuffer   cmd,
    const void*     root,
    GpuRange        indices,
    IndexFormat     format,
    u32             index_count,
    u32             instance_count,
    u32             first_index,
    i32             vertex_offset,
    u32             first_instance) noexcept
{
    if (root)
    {
        PHX_ASSERT((reinterpret_cast<uptr>(root) & 15u) == 0);
        rhi::CmdSetPushConstants(cmd, root, sizeof(root));
    }

    const VkIndexType vk_index_type = (format == IndexFormat::Uint16)
        ? VK_INDEX_TYPE_UINT16
        : VK_INDEX_TYPE_UINT32;

    const VkBindIndexBuffer3InfoKHR bind_info = {
        .sType = VK_STRUCTURE_TYPE_BIND_INDEX_BUFFER_3_INFO_KHR,
        .addressRange = {
            .address = static_cast<VkDeviceAddress>(reinterpret_cast<uptr>(indices.gpu)),
            .size = indices.size,
        },

        .addressFlags = k_address_flags,
        .indexType = vk_index_type,
    };

    VkCommandBuffer vk_cmd = vulkan::ToVkCommandBuffer(cmd);
    vkCmdBindIndexBuffer3KHR(vk_cmd, &bind_info);

    vkCmdDrawIndexed(
        vk_cmd,
        index_count,
        instance_count,
        first_index,
        vertex_offset,
        first_instance);
}

void phx::rhi::CmdDispatchMesh(
    CommandBuffer cmd,
    const void*   root,
    u32           group_count_x,
    u32           group_count_y,
    u32           group_count_z) noexcept
{
    if (root)
    {
        PHX_ASSERT((reinterpret_cast<uptr>(root) & 15u) == 0);
        rhi::CmdSetPushConstants(cmd, root, sizeof(root));
    }

    vkCmdDrawMeshTasksEXT(vulkan::ToVkCommandBuffer(cmd), group_count_x, group_count_y, group_count_z);
}

namespace
{
    VkPipelineStageFlags2 BarrierStageToVk(BarrierStage stage)
    {
        if (stage == BarrierStage::None)
            return VK_PIPELINE_STAGE_2_NONE;

        if (EnumHasAnyFlags(stage, BarrierStage::AllCommands))
            return VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

        VkPipelineStageFlags2 flags = 0;
        if (EnumHasAnyFlags(stage, BarrierStage::Indirect))          flags |= VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
        if (EnumHasAnyFlags(stage, BarrierStage::IndexInput))        flags |= VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT;
        if (EnumHasAnyFlags(stage, BarrierStage::Vertex))            flags |= VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
        if (EnumHasAnyFlags(stage, BarrierStage::Task))              flags |= VK_PIPELINE_STAGE_2_TASK_SHADER_BIT_EXT;
        if (EnumHasAnyFlags(stage, BarrierStage::Mesh))              flags |= VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT;
        if (EnumHasAnyFlags(stage, BarrierStage::DepthStencilTests)) flags |= VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        if (EnumHasAnyFlags(stage, BarrierStage::Fragment))          flags |= VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        if (EnumHasAnyFlags(stage, BarrierStage::ColorOutput))       flags |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        if (EnumHasAnyFlags(stage, BarrierStage::Compute))           flags |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        if (EnumHasAnyFlags(stage, BarrierStage::Transfer))          flags |= VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        if (EnumHasAnyFlags(stage, BarrierStage::Host))              flags |= VK_PIPELINE_STAGE_2_HOST_BIT;
        return flags;
    }

    VkAccessFlags2 BarrierAccessToVk(BarrierAccess access)
    {
        if (access == BarrierAccess::None)
            return VK_ACCESS_2_NONE;

        VkAccessFlags2 flags = 0;
        if (EnumHasAnyFlags(access, BarrierAccess::TransferRead))      flags |= VK_ACCESS_2_TRANSFER_READ_BIT;
        if (EnumHasAnyFlags(access, BarrierAccess::TransferWrite))     flags |= VK_ACCESS_2_TRANSFER_WRITE_BIT;
        if (EnumHasAnyFlags(access, BarrierAccess::ShaderRead))        flags |= VK_ACCESS_2_SHADER_READ_BIT;
        if (EnumHasAnyFlags(access, BarrierAccess::ShaderWrite))       flags |= VK_ACCESS_2_SHADER_WRITE_BIT;
        if (EnumHasAnyFlags(access, BarrierAccess::ColorRead))         flags |= VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
        if (EnumHasAnyFlags(access, BarrierAccess::ColorWrite))        flags |= VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        if (EnumHasAnyFlags(access, BarrierAccess::DepthStencilRead))  flags |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        if (EnumHasAnyFlags(access, BarrierAccess::DepthStencilWrite)) flags |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        if (EnumHasAnyFlags(access, BarrierAccess::IndirectRead))      flags |= VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
        if (EnumHasAnyFlags(access, BarrierAccess::IndexRead))         flags |= VK_ACCESS_2_INDEX_READ_BIT;
        if (EnumHasAnyFlags(access, BarrierAccess::HostRead))          flags |= VK_ACCESS_2_HOST_READ_BIT;
        // VK_EXT_descriptor_heap has no dedicated access flag of its own,
        // unlike VK_EXT_descriptor_buffer's VK_ACCESS_2_DESCRIPTOR_BUFFER_READ_BIT_EXT
        // -- a bindless index read through the heap is just an ordinary
        // shader read as far as sync2 is concerned.
        if (EnumHasAnyFlags(access, BarrierAccess::DescriptorRead))    flags |= VK_ACCESS_2_SHADER_READ_BIT;
        return flags;
    }
}

void rhi::CmdBarrier(
    CommandBuffer cmd,
    BarrierStage  src_stage,
    BarrierAccess src_access,
    BarrierStage  dst_stage,
    BarrierAccess dst_access)
{
    PHX_ASSERT(cmd.IsValid());

    VkMemoryBarrier2 barrier = {
        .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask  = BarrierStageToVk(src_stage),
        .srcAccessMask = BarrierAccessToVk(src_access),
        .dstStageMask  = BarrierStageToVk(dst_stage),
        .dstAccessMask = BarrierAccessToVk(dst_access),
    };

    VkDependencyInfo dep_info = {
        .sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers    = &barrier,
    };

    vkCmdPipelineBarrier2(vulkan::ToVkCommandBuffer(cmd), &dep_info);
}


// The memory <-> texture region both copy directions use.
static VkDeviceMemoryImageCopyKHR ToVkMemoryImageCopy(
    const VulkanTexture& texture, GpuRange memory, const TexturCopyDesc& copy_desc)
{
    const Format format = texture.format;
    const u32 block_dim = GetFormatBlockDim(format);
    const u64 bytes_per_block = GetFormatBytesPerBlock(format);
    const u64 row_pitch_bytes = copy_desc.row_pitch_bytes != 0
        ? copy_desc.row_pitch_bytes
        : GetRowPitch(format, copy_desc.extent.width);

    const u32 row_length_texels = copy_desc.row_pitch_bytes == 0
        ? 0
        : static_cast<u32>(copy_desc.row_pitch_bytes / bytes_per_block * block_dim);

    const u32 image_height_texels = copy_desc.slice_pitch_bytes == 0
        ? 0
        : static_cast<u32>(copy_desc.slice_pitch_bytes / row_pitch_bytes * block_dim);

    return {
        .sType = VK_STRUCTURE_TYPE_DEVICE_MEMORY_IMAGE_COPY_KHR,
        .addressRange = {
            .address = static_cast<VkDeviceAddress>(reinterpret_cast<uptr>(memory.gpu)),
            .size = memory.size
        },
        .addressFlags = k_address_flags,
        .addressRowLength   = row_length_texels,
        .addressImageHeight = image_height_texels,
        .imageSubresource = {
            .aspectMask     = GetAspectFlags(texture.vk_format),
            .mipLevel       = copy_desc.mip_level,
            .baseArrayLayer = copy_desc.base_slice,
            .layerCount     = copy_desc.slice_count == 0 ? VK_REMAINING_ARRAY_LAYERS : copy_desc.slice_count,
        },
        .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        .imageOffset = { copy_desc.offset.x, copy_desc.offset.y, copy_desc.offset.z },
        .imageExtent = { copy_desc.extent.width, copy_desc.extent.height, copy_desc.extent.depth },
    };
}

void rhi::CmdCopyMemoryToTexture(CommandBuffer cmd, GpuRange src, TextureHandle dest, const TexturCopyDesc& copy_desc)
{
    PHX_ASSERT(cmd.IsValid());
    VulkanTexture* dst_texture_impl = g_context.pool_textures.Get(dest);
    PHX_ASSERT(dst_texture_impl);

    if (!dst_texture_impl->layout_initialized)
    {
        vulkan::TransitionToGeneral(
            vulkan::ToVkCommandBuffer(cmd), dst_texture_impl->vk_image,
            GetAspectFlags(dst_texture_impl->vk_format), VK_IMAGE_LAYOUT_UNDEFINED,
            dst_texture_impl->mip_levels, dst_texture_impl->array_size);
        dst_texture_impl->layout_initialized = true;
    }

    const VkDeviceMemoryImageCopyKHR vk_region = ToVkMemoryImageCopy(*dst_texture_impl, src, copy_desc);
    const VkCopyDeviceMemoryImageInfoKHR vk_info = {
        .sType = VK_STRUCTURE_TYPE_COPY_DEVICE_MEMORY_IMAGE_INFO_KHR,
        .image = dst_texture_impl->vk_image,
        .regionCount = 1,
        .pRegions = &vk_region,
    };

    vkCmdCopyMemoryToImageKHR(vulkan::ToVkCommandBuffer(cmd), &vk_info);
}

void rhi::CmdCopyTextureToMemory(CommandBuffer cmd, TextureHandle src, GpuRange dest, const TexturCopyDesc& copy_desc)
{
    PHX_ASSERT(cmd.IsValid());
    const VulkanTexture* src_texture_impl = g_context.pool_textures.Get(src);
    PHX_ASSERT(src_texture_impl && src_texture_impl->layout_initialized);

    const VkDeviceMemoryImageCopyKHR vk_region = ToVkMemoryImageCopy(*src_texture_impl, dest, copy_desc);

    const VkCopyDeviceMemoryImageInfoKHR vk_info = {
        .sType = VK_STRUCTURE_TYPE_COPY_DEVICE_MEMORY_IMAGE_INFO_KHR,
        .image = src_texture_impl->vk_image,
        .regionCount = 1,
        .pRegions = &vk_region,
    };

    vkCmdCopyImageToMemoryKHR(vulkan::ToVkCommandBuffer(cmd), &vk_info);
}

void rhi::CmdCopyMemory(CommandBuffer cmd, GpuRange src, GpuRange dest)
{
    const VkDeviceMemoryCopyKHR vk_region = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_MEMORY_COPY_KHR,
        .srcRange = {
            .address = static_cast<VkDeviceAddress>(reinterpret_cast<uptr>(src.gpu)),
            .size = src.size,
        },
        .srcFlags = k_address_flags,
        .dstRange = {
            .address = static_cast<VkDeviceAddress>(reinterpret_cast<uptr>(dest.gpu)),
            .size = dest.size,
        },
        .dstFlags = k_address_flags,
    };
    const VkCopyDeviceMemoryInfoKHR vk_info = {
        .sType = VK_STRUCTURE_TYPE_COPY_DEVICE_MEMORY_INFO_KHR,
        .regionCount = 1,
        .pRegions = &vk_region,
    };
    
    vkCmdCopyMemoryKHR(vulkan::ToVkCommandBuffer(cmd), &vk_info);
}