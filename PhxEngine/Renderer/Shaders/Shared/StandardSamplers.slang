module StandardSamplers;

#include <StandardSamplerInterop.h>

public float4 SampleTexture(Texture2D tex, uint sampler_index, float2 uv)
{
    SamplerState s = SamplerDescriptorHeap[sampler_index];
    return tex.Sample(s, uv);
}
