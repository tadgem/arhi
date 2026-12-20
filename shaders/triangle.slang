// Rotating textured triangle shader shared by the Vulkan (SPIR-V) and WebGPU
// (WGSL) backends. The MVP matrix is supplied as four explicit row vectors to
// keep the uniform layout identical across Slang targets.

struct Uniforms
{
    float4 mvpRow0;
    float4 mvpRow1;
    float4 mvpRow2;
    float4 mvpRow3;
};

[[vk::binding(0, 0)]] ConstantBuffer<Uniforms> u;
[[vk::binding(1, 0)]] Texture2D<float4> patternTexture;
[[vk::binding(2, 0)]] SamplerState patternSampler;

struct VSInput
{
    float3 position : POSITION;
    float3 color : COLOR;
    float2 uv : TEXCOORD0;
};

struct VSOutput
{
    float4 position : SV_Position;
    float3 color : COLOR;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOutput vsMain(VSInput input)
{
    VSOutput output;
    float4 p = float4(input.position, 1.0);
    output.position = float4(
        dot(u.mvpRow0, p),
        dot(u.mvpRow1, p),
        dot(u.mvpRow2, p),
        dot(u.mvpRow3, p));
    output.color = input.color;
    output.uv = input.uv;
    return output;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target
{
    float4 texel = patternTexture.Sample(patternSampler, input.uv);
    float3 color = lerp(input.color, texel.rgb, 0.65);
    return float4(color, 1.0);
}
