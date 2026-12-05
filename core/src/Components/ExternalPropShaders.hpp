#pragma once

namespace IWXMVM::Components::ExternalPropRenderer::Shaders
{
    inline constexpr char Source[] = R"HLSL(
cbuffer DrawConstants : register(b0)
{
    float4 modelX, modelY, modelZ, modelOrigin;
    float4 eye, forward, leftAxis, upAxis;
    float4 tint;
    // inverse target dimensions, near distance, reversed depth
    float4 depth;
};

Texture2D<float> worldDepth : register(t0);
Texture2DMS<float> multisampleDepth : register(t1);
Texture2D<float4> albedo : register(t2);
SamplerState materialSampler : register(s0);

float4 SeedVS(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
float SeedPS(float4 pixel : SV_Position) : SV_Depth
{
    uint w, h;
    worldDepth.GetDimensions(w, h);
    uint2 source = min(uint2(pixel.xy * depth.xy * float2(w, h)), uint2(w - 1, h - 1));
    return worldDepth.Load(int3(source, 0));
}
float NearestSample(float4 pixel)
{
    uint w, h, samples;
    multisampleDepth.GetDimensions(w, h, samples);
    uint2 source = min(uint2(pixel.xy * depth.xy * float2(w, h)), uint2(w - 1, h - 1));
    float nearest = multisampleDepth.Load(source, 0);
    for (uint i = 1; i < samples; ++i)
    {
        float other = multisampleDepth.Load(source, i);
        nearest = depth.w > 0.5 ? max(nearest, other) : min(nearest, other);
    }
    return nearest;
}
float SeedMS(float4 pixel : SV_Position) : SV_Depth { return NearestSample(pixel); }
float ResolveMS(float4 pixel : SV_Position) : SV_Target { return NearestSample(pixel); }

struct Vertex { float3 position : POSITION; float3 normal : NORMAL; float2 uv : TEXCOORD0; };
struct Projected { float4 position : SV_Position; float3 normal : NORMAL; float2 uv : TEXCOORD0; };
Projected MeshVS(Vertex v)
{
    Projected o;
    float3 world = modelOrigin.xyz + v.position.x * modelX.xyz + v.position.y * modelY.xyz + v.position.z * modelZ.xyz;
    float3 delta = world - eye.xyz;
    float distance = dot(delta, forward.xyz);
    o.position = float4(-dot(delta, leftAxis.xyz) * leftAxis.w, dot(delta, upAxis.xyz) * upAxis.w,
                        depth.w > 0.5 ? depth.z : distance - depth.z, distance);
    o.normal = v.normal.x * modelX.xyz + v.normal.y * modelY.xyz + v.normal.z * modelZ.xyz;
    o.uv = v.uv;
    return o;
}
float4 MeshPS(Projected p) : SV_Target
{
    float4 color = tint * albedo.Sample(materialSampler, p.uv);
    clip(color.a - 0.5);
    float shade = 0.45 + 0.55 * saturate(dot(normalize(p.normal), normalize(float3(0.4, -0.3, 0.85))));
    return float4(color.rgb * shade, 1);
}
)HLSL";
}
