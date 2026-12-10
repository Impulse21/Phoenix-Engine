#include "ToneMapBlitPass.h"

#include <PhxEngine/Core/Log.h>
#include <PhxEngine/Core/Span.h>
#include <PhxEngine/Renderer/ShaderCompiler.h>
#include <PhxEngine/RHI/RHI.h>

using namespace phx;
using namespace phx::renderer;

namespace
{
    constexpr Log::Channel k_log = { "ToneMap Pass" };

    rhi::ShaderModuleHandle   s_vertex_shader;
    rhi::ShaderModuleHandle   s_fragment_shader;
    rhi::PipelineStateHandle  s_pipeline;

    // Mirrors ToneMapBlit.slang's PushConstants — keep these in sync.
    struct PushConstants
    {
        u32   scene_colour_index;
        float exposure;
    };

    rhi::ShaderModuleHandle CreateShaderModuleFromSpirv(const MemoryBuffer& spirv)
    {
        return rhi::CreateShaderModule({
            .byte_code = Span<u32>(
                reinterpret_cast<const u32*>(spirv.Data()),
                spirv.Size() / sizeof(u32)),
        });
    }
}

bool ToneMapBlitPass::Initialize()
{
    rhi::ViewportDesc present_desc;
    if (!rhi::GetViewportDesc(present_desc))
    {
        PHX_LOG_ERROR(k_log, "Initialize failed — RHI has no viewport yet");
        return false;
    }

    auto vs_result = ShaderCompiler::Compile("engine_shaders://ToneMapBlit.slang", "VS_Main", ShaderCompiler::Stage::Vertex);
    auto fs_result = ShaderCompiler::Compile("engine_shaders://ToneMapBlit.slang", "FS_Main", ShaderCompiler::Stage::Fragment);

    if (!vs_result || !fs_result)
    {
        PHX_LOG_ERROR(k_log, "Failed to compile ToneMapBlit.slang");
        return false;
    }

    s_vertex_shader   = CreateShaderModuleFromSpirv(vs_result.GetValue());
    s_fragment_shader = CreateShaderModuleFromSpirv(fs_result.GetValue());

    rhi::ShaderStageInfo stages[] = {
        { .stage = rhi::ShaderStage::VS, .module_handle = s_vertex_shader,   .entry_point = "VS_Main" },
        { .stage = rhi::ShaderStage::FS, .module_handle = s_fragment_shader, .entry_point = "FS_Main" },
    };

    rhi::Format colour_format = present_desc.format;

    s_pipeline = rhi::CreatePipelineState({
        .type           = rhi::PipelineType::Graphics,
        .shader_stages  = stages,
        .raster_state = {
            // RasterRenderState::cull_mode defaults to Back — explicitly
            // disable culling for this full-screen triangle.
            .cull_mode = rhi::RasterCullMode::None,
        },
        .prim_type      = rhi::PrimitiveType::TriangleList,
        .render_pass_info = {
            .color_attachments = Span<rhi::Format>(&colour_format, 1),
        },
    });

    PHX_LOG_INFO(k_log, "Initialized");
    return true;
}

void ToneMapBlitPass::Shutdown()
{
    if (s_pipeline.IsValid())
        rhi::DestroyPipelineState(s_pipeline);

    if (s_vertex_shader.IsValid())
        rhi::DestroyShaderModule(s_vertex_shader);

    if (s_fragment_shader.IsValid())
        rhi::DestroyShaderModule(s_fragment_shader);

    PHX_LOG_INFO(k_log, "Shutdown complete");
}

void phx::renderer::ToneMapBlitPass::AddPass(
    RenderGraphBuilder& rg_builder,
    rhi::GpuBumpAllocator& frame_gpu_allocator,
    GraphResource input,
    GraphResource output,
    float exposure)
{
    rg_builder.BeginPass("tonemap_pass")
        .Trivial()
        .Read ({
            .ref = input, .usage = renderer::usage::FragmentRead
        })
        .Write({
            .ref = output, .usage = renderer::usage::ColorTarget
        })
        .EndPass([input, output, frame_allocator = &frame_gpu_allocator, exposure](rhi::CommandBuffer cmd, const PassContext& pass_context) {

            const rhi::DescriptorIndex input_tex_index = pass_context.ResolveTextureDescriptor(input);

            PHX_ASSERT(input_tex_index != rhi::kInvalidDescriptorIndex);

            // The back buffer has no TextureHandle: use the viewport overload.
            if (pass_context.IsBackBuffer(output))
                rhi::CmdBeginRenderPass(cmd, {});
            else
                rhi::CmdBeginRenderPass(cmd, pass_context.ResolveTexture(output), {}, {}, {});

            rhi::CmdBindPipelineState(cmd, s_pipeline);

            rhi::GpuCpuRange<PushConstants> push_constant = frame_allocator->Alloc<PushConstants>();
            push_constant->scene_colour_index = input_tex_index;
            push_constant->exposure = exposure;

            const rhi::GpuRange root = push_constant.ToGpuRange();
            rhi::CmdDraw(cmd, root.gpu, 3);

            rhi::CmdEndRenderPass(cmd);
        });
}
