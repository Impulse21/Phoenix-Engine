#include <StandardSmaplerInterop.h>

import fxaa;
import standard_samplers;
// [[vk::binding(0, 0)]] Texture2D gScene;
// [[vk::binding(1, 0)]] SamplerState gLinearClamp;

struct FxaaPush
{
    float2 rcpFrame;   // (1/width, 1/height)
};
[[vk::push_constant]] ConstantBuffer<FxaaPush> gPush;

[shader("fragment")]
float4 fxaaFragment(float2 uv : TEXCOORD0) : SV_Target
{
    float4 c = fxaaPixelShader<12, false, false>(
        gScene, gLinearClamp, uv, gPush.rcpFrame, FxaaQualityParams.defaults());
    return float4(c.rgb, 1.0);   // returned alpha is luma; force 1 for the swapchain
}

