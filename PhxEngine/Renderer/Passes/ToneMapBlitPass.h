#pragma once

#include <PhxEngine/Renderer/RenderGraph.h>
#include <PhxEngine/RHI/GpuMemory/BumpAllocator.h>

namespace phx::renderer
{
    namespace ToneMapBlitPass
    {
        constexpr float k_default_exposure = 0.0f;

        bool Initialize();
        void Shutdown();

        // Tonemaps `input` (HDR, linear) into `output` as sRGB-encoded LDR.
        // `output` may be the back buffer, and must use the viewport format,
        // since the pipeline is built against it.
        void AddPass(
            RenderGraphBuilder& rg_builder,
            rhi::GpuBumpAllocator& frame_gpu_allocator,
            GraphResource input,
            GraphResource output,
            float exposure = k_default_exposure);
    }
}
