#pragma once

#include <PhxEngine/Renderer/RenderGraph.h>
#include <PhxEngine/RHI/GpuMemory/BumpAllocator.h>

namespace phx::renderer
{
    namespace FxaaPass
    {
        bool Initialize();
        void Shutdown();

        GraphResource AddPass(
            RenderGraphBuilder& rg_builder,
            rhi::GpuBumpAllocator& frame_gpu_allocator,
            GraphResource input,
            u32 width,
            u32 height);
    }
}