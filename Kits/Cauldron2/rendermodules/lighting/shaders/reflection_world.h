#if !RT_HYBRID_REFLECTIONS
#include "sample_ggx_vndf.h"
#endif

struct ReflectionSurface
{
    float4 albedo, emissive, pbr;
    uint64_t indices, positions, normals;
    uint64_t uv[2];
    uint64_t padding;
    uint4 strides;
    int4 textures;
    uint4 uvSets;
};

StructuredBuffer<uint2> ReflectionMeshRanges : register(RT_REFLECTION_MESH_SLOT);
StructuredBuffer<ReflectionSurface> ReflectionSurfaces : register(RT_REFLECTION_SURFACE_SLOT);
Texture2D<float4> ReflectionTextures[256] : register(RT_REFLECTION_TEXTURE_SLOT);
SamplerState ReflectionMaterialSampler : register(s5);

uint ReflectionVertexIndex(ReflectionSurface surface, uint index)
{
    uint64_t address = surface.indices + uint64_t(index) * surface.strides.x;
    if (surface.strides.x == 2)
        return vk::RawBufferLoad<uint16_t>(address, 2);
    return vk::RawBufferLoad<uint>(address, 4);
}

float3 InterpolateReflectionVector(uint64_t address, uint stride, uint3 vertices, float3 barycentric)
{
    return vk::RawBufferLoad<float3>(address + uint64_t(vertices.x) * stride, 4) * barycentric.x +
           vk::RawBufferLoad<float3>(address + uint64_t(vertices.y) * stride, 4) * barycentric.y +
           vk::RawBufferLoad<float3>(address + uint64_t(vertices.z) * stride, 4) * barycentric.z;
}

float4 SampleReflectionTexture(ReflectionSurface surface, uint channel, uint3 vertices, float3 barycentric, float lod)
{
    const int slot = surface.textures[channel];
    const uint64_t address = surface.uv[surface.uvSets[channel]];
    if (slot < 0 || !address)
        return 1.0f;
    const float2 uv = vk::RawBufferLoad<float2>(address + uint64_t(vertices.x) * 8u, 4) * barycentric.x +
                      vk::RawBufferLoad<float2>(address + uint64_t(vertices.y) * 8u, 4) * barycentric.y +
                      vk::RawBufferLoad<float2>(address + uint64_t(vertices.z) * 8u, 4) * barycentric.z;
    return ReflectionTextures[NonUniformResourceIndex(slot)].SampleLevel(ReflectionMaterialSampler, uv, lod);
}

float3 ShadeReflectionSurface(float3 position, float3 normal, float3 view, float3 albedo,
                              float metallic, float roughness, float3 emissive)
{
    MaterialInfo material;
    material.perceptualRoughness = clamp(roughness, 0.04f, 1.0f);
    material.alphaRoughness = material.perceptualRoughness * material.perceptualRoughness;
    material.metallic = saturate(metallic);
    material.baseColor = albedo * (1.0f - material.metallic);
    material.reflectance0 = lerp(MinReflectance.xxx, albedo, material.metallic);
    material.reflectance90 = 1.0f;
    float3 result = emissive + getIBLContribution(material, normal, view) * IBLFactor;
    for (int light = 0; light < LightInfo.LightCount; ++light)
    {
        const LightingResult lighting = ApplyPunctualLight(
            position, normal, view, material, LightInfo.LightInfo[light]);
#if RT_REFLECTION_FUSED
        if (all(lighting.GetComposed() == 0.0f)) continue;
#endif
        const float visibility = CalcShadows(position, normal, LightInfo.LightInfo[light], SamShadow, ShadowMapTextures);
        result += lighting.GetComposed() * visibility;
    }
    return result;
}

float3 ReflectionEnvironment(float3 direction, float roughness)
{
    return SamplePrefilteredCube(direction, 5.0f * roughness).rgb * IBLFactor;
}

float3 TraceWorldReflection(RayDesc ray, float roughness, out float distance, out uint flags)
{
    distance = ray.TMax;
    flags = 0;
    RayQuery<RAY_FLAG_CULL_NON_OPAQUE> query;
    query.TraceRayInline(LightingTlas, RAY_FLAG_NONE, 0xff, ray);
#if RT_COMPLETE_TRIANGLE_RAY_QUERY
    // Cauldron's Vulkan AS builder emits triangles. CullNonOpaque skips shader candidates.
    query.Proceed();
#else
    while (query.Proceed()) {}
#endif
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
        return ReflectionEnvironment(ray.Direction, roughness);
    distance = query.CommittedRayT();
    const float3 position = ray.Origin + ray.Direction * distance;
#if RT_REFLECTION_SURVEY
    const float4 clip = mul(SceneInfo.CameraInfo.ViewProjectionMatrix, float4(position, 1));
    flags = (clip.w <= 0.0f || any(abs(clip.xy) >= clip.w)) ? 3u : 1u;
#endif
    const uint mesh = query.CommittedInstanceID();
    const uint geometry = query.CommittedGeometryIndex();
    uint meshCount, stride;
    ReflectionMeshRanges.GetDimensions(meshCount, stride);
    if (!mesh || mesh >= meshCount)
        return ReflectionEnvironment(ray.Direction, roughness);
    const uint2 range = ReflectionMeshRanges[mesh];
    if (geometry >= range.y)
        return ReflectionEnvironment(ray.Direction, roughness);
    const ReflectionSurface surface = ReflectionSurfaces[range.x + geometry];
    const uint triangleIndex = query.CommittedPrimitiveIndex();
    if (!surface.indices || !surface.positions || triangleIndex >= uint(surface.pbr.w))
        return ReflectionEnvironment(ray.Direction, roughness);
    const uint primitive = triangleIndex * 3u;
    const uint3 vertices = uint3(ReflectionVertexIndex(surface, primitive),
        ReflectionVertexIndex(surface, primitive + 1), ReflectionVertexIndex(surface, primitive + 2));
    if (any(vertices >= surface.strides.w))
        return ReflectionEnvironment(ray.Direction, roughness);
#if RT_REFLECTION_SURVEY
    flags |= 4u;
#endif
    const float2 uv = query.CommittedTriangleBarycentrics();
    const float3 barycentric = float3(1.0f - uv.x - uv.y, uv);
    float3 localNormal;
    if (surface.normals)
    {
        localNormal = InterpolateReflectionVector(surface.normals, surface.strides.z, vertices, barycentric);
    }
    else
    {
        const float3 a = vk::RawBufferLoad<float3>(surface.positions + uint64_t(vertices.x) * surface.strides.y, 4);
        const float3 b = vk::RawBufferLoad<float3>(surface.positions + uint64_t(vertices.y) * surface.strides.y, 4);
        const float3 c = vk::RawBufferLoad<float3>(surface.positions + uint64_t(vertices.z) * surface.strides.y, 4);
        localNormal = cross(b - a, c - a);
    }
    const float3 transformed = mul(localNormal, (float3x3)query.CommittedWorldToObject3x4());
    float3 normal = dot(transformed, transformed) > 1e-12f ? normalize(transformed) : -ray.Direction;
    if (dot(normal, ray.Direction) > 0) normal = -normal;
    const float lod = clamp(log2(1.0f + roughness * distance), 0.0f, 6.0f);
    const float3 albedo = surface.albedo.rgb * SampleReflectionTexture(surface, 0, vertices, barycentric, lod).rgb;
    const float3 emissive = surface.emissive.rgb * SampleReflectionTexture(surface, 1, vertices, barycentric, lod).rgb;
    const float2 material = surface.pbr.xy * SampleReflectionTexture(surface, 2, vertices, barycentric, lod).bg;
    return ShadeReflectionSurface(position, normal, -ray.Direction, albedo, material.x, material.y, emissive);
}

#if RT_HYBRID_REFLECTIONS
float3 ShadeScreenReflection(uint2 hitPixel, uint2 renderSize, RayDesc ray, out float distance)
{
    const float2 uv = (float2(hitPixel) + 0.5f) / renderSize;
    const float4 world = mul(SceneInfo.CameraInfo.InvViewProjectionMatrix,
        float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), DepthTexture[hitPixel].x, 1));
    const float3 position = world.xyz / world.w;
    const float3 normal = DeCompressNormals(NormalTexture[hitPixel].xyz);
    const float2 pbr = AoRoughnessMetallicTexture[hitPixel].gb;
    distance = max(ray.TMin, dot(position - ray.Origin, ray.Direction));
    return ShadeReflectionSurface(position, normal, -ray.Direction,
        BaseColorAlphaTexture[hitPixel].rgb, pbr.y, sqrt(pbr.x), 0.0f);
}
#endif

float3 MakeReflectionDirection(float3 normal, float3 view, float roughness, uint2 pixel, uint sampleIndex)
{
    const float3 axis = abs(normal.y) < 0.95f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 tangent = normalize(cross(axis, normal));
    const float3 bitangent = cross(normal, tangent);
    const uint hash = (pixel.x * 1597334677u) ^ (pixel.y * 3812015801u);
#if RT_REFLECTION_ANIMATED_SAMPLES
    sampleIndex += ShadowSampleFrame & 255u;
#endif
    const float2 seed = frac(float2(hash & 65535u, hash >> 16) / 65536.f +
                             float(sampleIndex) * float2(0.75487766f, 0.56984029f));
    const float alpha = max(0.005f, roughness * roughness);
    const float3 h = SampleGGXVNDF(float3(dot(view, tangent), dot(view, bitangent), max(1e-4f, dot(view, normal))),
        alpha, alpha, seed.x, seed.y);
    const float3 direction = reflect(-view, tangent * h.x + bitangent * h.y + normal * h.z);
    return dot(direction, normal) > 0.0f ? direction : reflect(-view, normal);
}

float3 ReflectionWeight(float3 normal, float3 view, float3 color, float roughness, float metallic)
{
    const float3 f0 = lerp(MinReflectance.xxx, color, metallic);
    const float grazing = pow(1.0f - saturate(dot(normal, view)), 5.0f);
    return lerp(f0, 1.0f, grazing) * (1.0f - smoothstep(0.52f, 0.76f, roughness));
}

RayDesc CreateWorldReflectionRay(float3 position, float3 normal, float3 direction)
{
    RayDesc ray;
    ray.Origin = position + 0.008f * normal;
    ray.Direction = direction;
    ray.TMin = 0.002f;
    ray.TMax = RT_REFLECTION_RANGE;
    return ray;
}

float3 ShadeWorldReflection(float3 position, float3 normal, float3 baseColor, float roughness,
                            float metallic, uint2 renderSize, uint2 pixel)
{
    const float3 view = normalize(SceneInfo.CameraInfo.CameraPos.xyz - position);
    const float3 weight = ReflectionWeight(normal, view, baseColor, roughness, metallic);
    if (max(weight.r, max(weight.g, weight.b)) < 0.015f)
        return 0.0f;
    RayDesc ray = CreateWorldReflectionRay(position, normal, 0.0f);
    float3 sum = 0.0f;
    [loop]
    for (uint i = 0; i < RT_REFLECTION_SAMPLES; ++i)
    {
        ray.Direction = MakeReflectionDirection(normal, view, roughness, pixel, i);
        float3 incoming;
        float distance;
        uint flags;
#if RT_HYBRID_REFLECTIONS
        uint2 hitPixel;
        if (TraceScreenReflection(ray, renderSize, hitPixel))
            incoming = ShadeScreenReflection(hitPixel, renderSize, ray, distance);
        else
#endif
            incoming = TraceWorldReflection(ray, roughness, distance, flags);
        sum += incoming - ReflectionEnvironment(ray.Direction, roughness);
    }
    return weight * sum / RT_REFLECTION_SAMPLES;
}
