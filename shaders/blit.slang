// Fullscreen triangle that copies a rendered/storage texture to the main
// framebuffer. Built as a render pipeline so it can target swapchain images
// on both Vulkan and WebGPU.

[[vk::binding(0, 0)]] Texture2D<float4> sourceTexture;

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vsMain(uint vertexId : SV_VertexID)
{
    VSOutput output;
    float2 uv = float2(float((vertexId << 1) & 2), float(vertexId & 2));
    float2 clip = uv * 2.0 - 1.0;
    output.position = float4(clip, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fsMain(float4 position : SV_Position) : SV_Target
{
    return sourceTexture.Load(int3(int2(position.xy), 0));
}
