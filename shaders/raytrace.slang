// Vulkan-only ray traced textured triangle. The same MVP matrix used by the
// raster example is inverted in the ray generation shader to unproject each
// pixel into model space, so the triangle rotates in place identically.

struct RayPayload
{
    float4 color;
};

struct Uniforms
{
    float4 mvpRow0;
    float4 mvpRow1;
    float4 mvpRow2;
    float4 mvpRow3;
    float4 invMvpRow0;
    float4 invMvpRow1;
    float4 invMvpRow2;
    float4 invMvpRow3;
};

[[vk::binding(0, 0)]] uniform RaytracingAccelerationStructure scene;
[[vk::binding(1, 0)]] ConstantBuffer<Uniforms> u;
[[vk::binding(2, 0)]] [format("rgba8")] WTexture2D<float4> outputTexture;
[[vk::binding(3, 0)]] Texture2D<float4> patternTexture;
[[vk::binding(4, 0)]] SamplerState patternSampler;

float4 applyInvMvp(float4 v)
{
    return float4(
        dot(u.invMvpRow0, v),
        dot(u.invMvpRow1, v),
        dot(u.invMvpRow2, v),
        dot(u.invMvpRow3, v));
}

[shader("raygeneration")]
void rayGenMain()
{
    uint2 pixel = DispatchRaysIndex().xy;
    uint2 dims = DispatchRaysDimensions().xy;

    float2 ndc = (float2(pixel) + 0.5) / float2(dims) * 2.0 - 1.0;
    float2 clip = float2(ndc.x, -ndc.y);

    float4 nearH = applyInvMvp(float4(clip, 0.0, 1.0));
    float4 farH = applyInvMvp(float4(clip, 1.0, 1.0));
    float3 origin = nearH.xyz / nearH.w;
    float3 farPoint = farH.xyz / farH.w;

    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = normalize(farPoint - origin);
    ray.TMin = 0.0;
    ray.TMax = 100.0;

    RayPayload payload;
    payload.color = float4(0.02, 0.03, 0.06, 1.0);
    TraceRay(scene, RAY_FLAG_NONE, 0xFF, 0, 0, 0, ray, payload);

    outputTexture.Store(int2(pixel), payload.color);
}

[shader("miss")]
void missMain(inout RayPayload payload : SV_RayPayload)
{
    payload.color = float4(0.02, 0.03, 0.06, 1.0);
}

[shader("closesthit")]
void closestHitMain(
    inout RayPayload payload : SV_RayPayload,
    in BuiltInTriangleIntersectionAttributes attributes : SV_IntersectionAttributes)
{
    float2 bc = attributes.barycentrics;
    float w0 = 1.0 - bc.x - bc.y;
    // Match the triangle UVs: v0 = (0.5, 0), v1 = (0, 1), v2 = (1, 1).
    float2 uv = float2(0.5, 0.0) * w0 + float2(0.0, 1.0) * bc.x + float2(1.0, 1.0) * bc.y;
    float4 texel = patternTexture.SampleLevel(patternSampler, uv, 0.0);

    float3 vertexColor = float3(w0, bc.x, bc.y);
    payload.color = float4(lerp(vertexColor, texel.rgb, 0.65), 1.0);
}
