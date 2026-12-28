// Cube.slang — minimal test shader for rendering a coloured cube.
//
// Vertex data lives in a real GPU buffer (see CubeApp::OnInit), read here
// through a buffer-device-address pointer in DrawData,
// indexed by SV_VertexID. The index buffer itself is bound the normal way
// (rhi::DrawIndex / vkCmdBindIndexBuffer3KHR), so SV_VertexID already is
// the post-index vertex index — no manual index dereference needed here.
//
// Expects a single push constant: a BDA pointer to DrawData, which holds the
// vertex buffer pointer and a model * view * projection matrix (mvp), laid
// out row-major to match
// hlslpp's native float4x4 layout and the engine's default Slang session
// matrix layout (see ShaderCompiler::InitParams::matrix_layout) — pushed
// as-is, no transpose. hlslpp's default HLSLPP_LOGICAL_LAYOUT is row-major,
// meaning its matrices are built for "vector * matrix" (row-vector-on-left)
// — mul() below must take the position first to match, not the usual
// mul(matrix, vector).

#include "Cube_interop.h"

[[vk::push_constant]]
ConstantBuffer<DrawData*> g_draw_data;

static const float3 kFaceColours[6] =
{
    float3(1.0, 0.2, 0.2), // back   — red
    float3(0.2, 1.0, 0.2), // front  — green
    float3(0.2, 0.2, 1.0), // left   — blue
    float3(1.0, 1.0, 0.2), // right  — yellow
    float3(1.0, 0.2, 1.0), // top    — magenta
    float3(0.2, 1.0, 1.0), // bottom — cyan
};

struct VertexOutput
{
    float4 position : SV_Position;
    float3 colour   : COLOR0;
    float3 normal : NORMAL0;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VertexOutput VS_Main(uint vertex_id: SV_VertexID)
{
    const uint face_index = vertex_id / 4;
    Vertex v = g_draw_data->vertices[vertex_id];

    VertexOutput output;
    output.position = mul(float4(v.position, 1.0), g_draw_data->mvp);
    output.colour   = kFaceColours[face_index];
    output.normal   = v.normal;
    output.uv       = v.uv;
    return output;
}

[shader("fragment")]
float4 FS_Main(VertexOutput input): SV_Target
{
    if (g_draw_data->texture != ~0u)
    {
        Texture2D<float4> texture = ResourceDescriptorHeap[g_draw_data->texture];
        SamplerState      sampler = SamplerDescriptorHeap[g_draw_data->sampler];

        float4 texel = texture.Sample(sampler, input.uv);
        input.colour = texel.xyz;
    }

    // Phong logic as before
    float3 light_dir = normalize(float3(0.5, 1.0, -0.5));
    float3 light_colour = float3(1.0, 1.0, 1.0);
    float3 view_dir = normalize(float3(0.0, -1.0, 0.0));

    // Ambient
    float3 ambient = 0.1 * input.colour.xyz;

    // Diffuse
    float3 N = normalize(input.normal);
    float diff = max(dot(N, light_dir), 0.0);
    float3 diffuse = diff * light_colour * input.colour.xyz;

    // Specular
    float3 reflect_dir = reflect(-light_dir, N);
    float spec = pow(max(dot(view_dir, reflect_dir), 0.0), 32.0);
    float3 specular = float3(0.5) * spec * light_colour;

    float3 final_colour = pow(ambient + diffuse + specular, float3(1.0 / 2.2));
    return float4(final_colour, 1.0);
}
