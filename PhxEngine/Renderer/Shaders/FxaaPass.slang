#include <StandardSamplerInterop.h>

import Fxaa;
struct PushConstants
{
    uint   scene_colour_index;  // caller-resolved bindless SRV index of the blit source
    uint   _pad;                // keeps rcp_frame at offset 8; mirrors FxaaPass.cpp
    float2 rcp_frame;            // (1/width, 1/height)
};

[[vk::push_constant]]
ConstantBuffer<PushConstants*> g_push_constants;

// -- Common Fullscreen quad pass ---
// TODO: Make a common include for this, since it's used in multiple places.
// Specicilly post processing passes like FXAA, TAA, etc.
struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VertexOutput VS_Main(uint vertex_id: SV_VertexID)
{
    VertexOutput output;
    output.uv       = float2((vertex_id << 1) & 2, vertex_id & 2);
    output.position = float4(output.uv * 2.0 - 1.0, 0.0, 1.0);

    return output;
}

[shader("fragment")]
float4 FS_Main(VertexOutput input) : SV_Target
{
    Texture2D scene_colour = ResourceDescriptorHeap[g_push_constants->scene_colour_index];
    SamplerState linear_clamp = SamplerDescriptorHeap[StandardSampler.LinearClamp];

    float4 c = fxaaPixelShader<12, true, false>(  // GreenAsLuma: tonemap output is sRGB-encoded, alpha is unused
        scene_colour,
        linear_clamp,
        input.uv,
        g_push_constants->rcp_frame,
        FxaaQualityParams.defaults());

    return float4(c.rgb, 1.0);
}

