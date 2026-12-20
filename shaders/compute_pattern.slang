// Compute shader that fills a storage texture with an animated procedural
// pattern. The texture is then blitted to the main framebuffer.

struct Uniforms
{
    float2 resolution;
    float time;
    float padding;
};

[[vk::binding(0, 0)]] ConstantBuffer<Uniforms> u;
[[vk::binding(1, 0)]] [format("rgba8")] WTexture2D<float4> outputTexture;

[shader("compute")]
[numthreads(8, 8, 1)]
void csMain(uint3 id : SV_DispatchThreadID)
{
    uint width = uint(u.resolution.x);
    uint height = uint(u.resolution.y);
    if (id.x >= width || id.y >= height)
        return;

    float2 uv = (float2(id.xy) + 0.5) / u.resolution;
    float2 p = uv * 2.0 - 1.0;
    float t = u.time;

    float r = length(p);
    float angle = atan2(p.y, p.x);
    float rings = 0.5 + 0.5 * sin(28.0 * r - t * 3.0);
    float swirl = 0.5 + 0.5 * sin(angle * 6.0 + 9.0 * r - t * 2.0);
    float grid = sin(uv.x * 6.2831853 * 16.0) * sin(uv.y * 6.2831853 * 16.0);

    float3 color;
    color.r = 0.5 + 0.5 * sin(6.2831853 * (uv.x + t * 0.05));
    color.g = 0.5 + 0.5 * sin(6.2831853 * (uv.y + 0.33 + t * 0.07));
    color.b = 0.5 + 0.5 * sin(6.2831853 * (r * 0.75 + 0.66 - t * 0.09));

    color *= lerp(0.35, 1.0, rings);
    float3 inverted = float3(1.0 - color.r, 1.0 - color.g, 1.0 - color.b);
    color = lerp(color, inverted * (0.5 + 0.5 * swirl), 0.35);
    color *= lerp(1.0, 0.82, grid * grid);

    outputTexture.Store(int2(id.xy), float4(saturate(color), 1.0));
}
