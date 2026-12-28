#include "RHIVulkan.h"

#include <PhxEngine/Core/Log.h>

#include <bit>

using namespace phx;
using namespace phx::rhi;
using namespace phx::rhi::vulkan;

namespace
{
    constexpr VkMemoryPropertyFlags k_forbidden_memory_properties =
        VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT |
        VK_MEMORY_PROPERTY_PROTECTED_BIT |
        VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD |
        VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD;

    constexpr VkMemoryPropertyFlags k_cpu_visible_memory_properties =
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

    constexpr VkMemoryPropertyFlags k_upload_memory_properties =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

    constexpr VkBufferUsageFlags k_always_on_usage =
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
        VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
        VK_BUFFER_USAGE_TRANSFER_DST_BIT;

    // Backing VkBuffer + VkDeviceMemory for a GpuHeap — for host-visible
    // memory types also a persistent mapping, plus its BDA base address.
    struct BufferInternal
    {
        VkBuffer        vk_buffer    = VK_NULL_HANDLE;
        VkDeviceMemory  vk_memory    = VK_NULL_HANDLE;
        void*           mapped_ptr   = nullptr;
        VkDeviceAddress base_address = 0;
    };

    bool IsUsableMemoryType(const VkPhysicalDeviceMemoryProperties& properties, u32 index)
    {
        const VkMemoryType& type = properties.memoryTypes[index];
        if ((type.propertyFlags & k_forbidden_memory_properties) != 0)
            return false;

        return (properties.memoryHeaps[type.heapIndex].flags & VK_MEMORY_HEAP_TILE_MEMORY_BIT_QCOM) == 0;
    }
}

bool phx::rhi::vulkan::FindMemoryType(u32   type_filter,
    VkMemoryPropertyFlags required_memory_flags,
    VkMemoryPropertyFlags preferred_memory_flags,
    VkMemoryPropertyFlags avoided_memory_flags,
    VkDeviceSize          min_heap_size,
    u32&                  output)
{
        bool has_best        = false;
        bool best_is_avoided = false;

        u32          best           = 0;
        u32          best_score     = 0;
        VkDeviceSize best_heap_size = 0;

        const VkPhysicalDeviceMemoryProperties& vk_device_memory_properties =
            g_context.vk_physical_device_mem_properties;
        for (u32 i = 0; i < vk_device_memory_properties.memoryTypeCount; ++i)
        {
            if ((type_filter & (1u << i)) == 0)
                continue;

            const VkMemoryPropertyFlags flags = vk_device_memory_properties.memoryTypes[i].propertyFlags;
            if ((flags & required_memory_flags) != required_memory_flags)
                continue;

            if (!IsUsableMemoryType(vk_device_memory_properties, i))
                continue;

            const auto          heap_index = vk_device_memory_properties.memoryTypes[i].heapIndex;
            const VkMemoryHeap& heap       = vk_device_memory_properties.memoryHeaps[heap_index];
            if (heap.size < min_heap_size)
                continue;

            const bool is_avoided = (flags & avoided_memory_flags) != 0;
            const u32  score      = static_cast<u32>(std::popcount(flags & preferred_memory_flags));

            if (!has_best || (best_is_avoided && !is_avoided) ||
                (best_is_avoided == is_avoided &&
                    (score > best_score || (score == best_score && heap.size > best_heap_size))))
            {
                best            = i;
                has_best        = true;
                best_is_avoided = is_avoided;
                best_score      = score;
                best_heap_size  = heap.size;
            }
        }

        if (!has_best)
            return false;

        output = best;
        return true;
}

namespace
{
    BufferInternal  CreateBackingBuffer(
        VkDeviceSize size,
        VkBufferUsageFlags usage_flags,
        VkMemoryPropertyFlags required_memory_flags,
        VkMemoryPropertyFlags preferred_memory_flags,
        VkMemoryPropertyFlags avoided_memory_flags = 0) noexcept
    {
        BufferInternal backing_buf;

        VkDevice vk_device = g_context.vk_device;

        // Uploads write on the transfer queue what the graphics queue then reads.
        std::array<u32, 3> queue_families = {};
        const u32 num_queue_families = g_context.queue_family_indices.GetDistinct(queue_families);

        VkBufferCreateInfo buffer_info = {
            .sType                 = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size                  = size,
            .usage                 = usage_flags,
            .sharingMode           = num_queue_families > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = num_queue_families,
            .pQueueFamilyIndices   = queue_families.data(),
        };

        // -- Create Buffer ---
        vulkan_check(
            vkCreateBuffer(vk_device, &buffer_info, nullptr, &backing_buf.vk_buffer));

        // -- Buffer doesn't have any memory yet,so we must allocate the memory ---
        VkMemoryRequirements backing_mem_req;
        vkGetBufferMemoryRequirements(vk_device, backing_buf.vk_buffer, &backing_mem_req);

        /*
            https://vulkan-tutorial.com/Vertex_buffers/Vertex_buffer_creation
            The VkMemoryRequirements struct has three fields:
                size:       The size of the required amount of memory in bytes, may differ from bufferInfo.size.
                alignment:  The offset in bytes where the buffer begins in the allocated region of memory, depends 
                            on bufferInfo.usage and bufferInfo.flags.
                memoryTypeBits: Bit field of the memory types that are suitable for the buffer.

        */
        u32        memory_type     = 0;
        const bool has_memory_type = FindMemoryType(backing_mem_req.memoryTypeBits,
            required_memory_flags,
            preferred_memory_flags,
            avoided_memory_flags,
            backing_mem_req.size,
            memory_type);

        if (!has_memory_type)
        {
            PHX_LOG_ERROR(Log::Channels::RHI, "Failed to get backing device memory. Aborting");
            std::abort();
        }
        
        // Required for Device Address extension
        const VkMemoryAllocateFlagsInfo flags_info = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
            .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT,
        };

        const VkMemoryAllocateInfo allocate_info = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext = &flags_info,
            .allocationSize = backing_mem_req.size,
            .memoryTypeIndex = memory_type,
        };

        vulkan_check(
            vkAllocateMemory(vk_device, &allocate_info, nullptr, &backing_buf.vk_memory)
        );
        
        vulkan_check(
            vkBindBufferMemory(vk_device, backing_buf.vk_buffer, backing_buf.vk_memory, 0)
        );

        if ((required_memory_flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0)
        {
            vulkan_check(
                vkMapMemory(vk_device, backing_buf.vk_memory, 0, VK_WHOLE_SIZE, 0, &backing_buf.mapped_ptr)
            );
        }


        const VkBufferDeviceAddressInfo address_info = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
            .buffer = backing_buf.vk_buffer,
        };

        backing_buf.base_address = vkGetBufferDeviceAddress(vk_device, &address_info);

        return backing_buf;
    }
}

// -- New

namespace 
{
    [[nodiscard]] phx::rhi::GpuHeap AllocateGpuDescriptorHeap(u64 size, phx::rhi::GpuMemoryType memory_type) noexcept
    {
        PHX_ASSERT(memory_type == GpuMemoryType::TextureDescriptorHeap || memory_type == GpuMemoryType::SamplerDescriptorHeap);

        const VkPhysicalDeviceDescriptorHeapPropertiesEXT& heap_properties = g_context.vk_physical_device_heap_properties;

        const bool         is_texture_heap = memory_type == GpuMemoryType::TextureDescriptorHeap;

        const VkDeviceSize heap_alignment = is_texture_heap
            ? heap_properties.resourceHeapAlignment
            : heap_properties.samplerHeapAlignment;

        const vulkan::DescriptorHeapReservedRange reserved_range =
            vulkan::GetDescriptorHeapReservedRange(heap_properties, is_texture_heap, size);

        const VkDeviceSize bind_size = reserved_range.offset + reserved_range.size;
        const VkDeviceSize allocation_alignment = heap_alignment > k_gpu_allocation_alignment 
            ? heap_alignment 
            : k_gpu_allocation_alignment;
            
        const VkDeviceSize alignment_padding = allocation_alignment - 1;
        const VkDeviceSize backing_size = bind_size + alignment_padding;

        BufferInternal backing_buffer = 
            CreateBackingBuffer(
                backing_size,
                k_always_on_usage | VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT,
                k_cpu_visible_memory_properties,
                0);

        BufferInternal* internal_state = new BufferInternal(std::move(backing_buffer));


        const VkDeviceAddress gpu_address = AlignUp(internal_state->base_address, allocation_alignment);
        const VkDeviceSize allocation_offset = gpu_address - internal_state->base_address;

        // TODO: Add GPU Memory Tracker to detect failed releases
        return GpuHeap {
            .range = {
                .cpu    = static_cast<byte*>(internal_state->mapped_ptr) + allocation_offset,
                .gpu    = reinterpret_cast<byte*>(static_cast<uptr>(gpu_address)),
                .size   = size
            },
            .internal_state = internal_state
        };
    }
}

[[nodiscard]] phx::rhi::GpuHeap phx::rhi::AllocateGpuHeap(u64 size, phx::rhi::GpuMemoryType memory_type) noexcept
{
    // TODO: Handle Texture and Sampler heaps
    if (memory_type == GpuMemoryType::TextureDescriptorHeap || memory_type == GpuMemoryType::SamplerDescriptorHeap)
        return AllocateGpuDescriptorHeap(size, memory_type);

    VkMemoryPropertyFlags required = 0;
    VkMemoryPropertyFlags preferred = 0;
    VkMemoryPropertyFlags avoided = 0;

    switch (memory_type)
    {
    case GpuMemoryType::CpuVisible:
        required = k_cpu_visible_memory_properties;
        break;
    case GpuMemoryType::GpuOnly:
        required = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        avoided = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
        break;
    case GpuMemoryType::ReadBack:
        required = k_cpu_visible_memory_properties;
        preferred = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        break;
    case GpuMemoryType::Upload:
        required = k_upload_memory_properties;
        avoided = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        break;
    default:
        assert(false && "create_gpu_heap received an invalid memory type");
        return {};
    }

    BufferInternal backing_buffer = CreateBackingBuffer(size, k_always_on_usage, required, preferred, avoided);
    BufferInternal* internal_state = new BufferInternal(std::move(backing_buffer));

    // TODO: Add GPU Memory Tracker to detect failed releases
    return GpuHeap {
        .range = {
            .cpu    = static_cast<byte*>(internal_state->mapped_ptr),
            .gpu    = reinterpret_cast<byte*>(static_cast<uptr>(internal_state->base_address)),
            .size   = size
        },
        .internal_state = internal_state
    };
}

void phx::rhi::DestroyGpuHeap(const phx::rhi::GpuHeap& heap) noexcept
{
   if (heap.internal_state == nullptr)
       return;

    VkDevice vk_device = g_context.vk_device;
    BufferInternal* backing_buffer = static_cast<BufferInternal*>(heap.internal_state);

    if (backing_buffer->mapped_ptr)
    {
        vkUnmapMemory(vk_device, backing_buffer->vk_memory);
        backing_buffer->mapped_ptr = nullptr;
    }
        
    vkDestroyBuffer(vk_device, backing_buffer->vk_buffer, nullptr);
    vkFreeMemory(vk_device, backing_buffer->vk_memory, nullptr);
    delete backing_buffer;
}


[[nodiscard]] phx::rhi::TextureHeap phx::rhi::AllocateTextureHeap(u64 size) noexcept
{
    PHX_ASSERT(g_context.texture_memory_type != VK_MAX_MEMORY_TYPES);

    TextureHeapInternal* texture_heap_internal = new TextureHeapInternal();

    const VkMemoryAllocateInfo allocate_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = size,
        .memoryTypeIndex = g_context.texture_memory_type,
    };

    vulkan_check(
        vkAllocateMemory(g_context.vk_device, &allocate_info, nullptr, &texture_heap_internal->vk_memory));

    return {
        .size = size,
        .internal_state = texture_heap_internal,
    };
}

void phx::rhi::DestroyTextureHeap(const phx::rhi::TextureHeap& heap) noexcept
{
    if (heap.internal_state == nullptr)
        return;

        
    vkFreeMemory(g_context.vk_device, heap.internal_state->vk_memory, nullptr);
    delete heap.internal_state;
}
