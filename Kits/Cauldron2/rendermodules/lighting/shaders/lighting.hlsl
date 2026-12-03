// This file is part of the FidelityFX SDK.
//
// Copyright (C) 2026 Advanced Micro Devices, Inc.
// 
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#include "fullscreen.hlsl"

#include "surfacerendercommon.h"

//////////////////////////////////////////////////////////////////////////
// Texture definitions
RWTexture2D<float4> ColorTarget : register(u0);

Texture2D    BaseColorAlphaTexture                            : register(t0);
Texture2D    NormalTexture                                    : register(t1);
Texture2D    AoRoughnessMetallicTexture                       : register(t2);
Texture2D    DepthTexture                                     : register(t3);


SamplerState SamPointClamp : register(s0);
SamplerComparisonState SamShadow : register(s1);

//////////////////////////////////////////////////////////////////////////
// SceneInformation, contains scene data for current frame
// Fullscreen.hlsl binds to b0, so contants need to start at b1 if using fullscreen.hlsl
cbuffer CBSceneInformation : register(b0)
{
    SceneInformation SceneInfo;
};

cbuffer CBLightInformation : register(b1)
{
    SceneLightingInformation LightInfo;
}


Texture2D    brdfTexture                                      : register(t4);
TextureCube  irradianceCube                                   : register(t5);
TextureCube  prefilteredCube                                  : register(t6);

SamplerState samBRDF                                          : register(s2);
SamplerState samIrradianceCube                                : register(s3);
SamplerState samPrefilteredCube                               : register(s4);

// ------------------------------------------------------
// IBL --------------------------------------------------
// ------------------------------------------------------
float4 SampleBRDFTexture(float2 uv)
{
    return brdfTexture.SampleLevel(samBRDF, uv, 0);
}

float4 SampleIrradianceCube(float3 n)
{
    return irradianceCube.SampleLevel(samIrradianceCube, n, 0);
}

float4 SamplePrefilteredCube(float3 reflection, float lod)
{
    return prefilteredCube.SampleLevel(samPrefilteredCube, reflection, lod);
}

#if RT_LIGHTING
RaytracingAccelerationStructure LightingTlas : register(RT_TLAS_REGISTER);
#if RT_HYBRID_REFLECTIONS
Texture2D<float> ReflectionDepthHierarchy : register(RT_HIERARCHY_REGISTER);
#define FFX_SSSR_OPTION_INVERTED_DEPTH RT_INVERTED_DEPTH
#if RT_INVERTED_DEPTH
#define FFX_SSSR_INVERTED_DEPTH_RANGE
#endif
#define f32 float
#define g_inv_proj SceneInfo.CameraInfo.InvProjectionMatrix
float3 InvProjectPosition(float3 position, float4x4 inverseProjection)
{
    const float4 view = mul(inverseProjection,
        float4(position.xy * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), position.z, 1));
    return view.xyz / view.w;
}
float FFX_SSSR_LoadDepth(int2 position, int mip)
{
    uint width, height, levels;
    if (mip == 0)
    {
        DepthTexture.GetDimensions(width, height);
        return DepthTexture.Load(int3(clamp(position, 0, int2(width, height) - 1), 0)).x;
    }
    ReflectionDepthHierarchy.GetDimensions(mip - 1, width, height, levels);
    return ReflectionDepthHierarchy.Load(int3(clamp(position, 0, int2(width, height) - 1), mip - 1));
}
float3 FFX_SSSR_LoadWorldSpaceNormal(int2 position)
{
    return DeCompressNormals(NormalTexture[position].xyz);
}
#include "ffx_sssr_intersect.h"
#include "sample_ggx_vndf.h"
#undef g_inv_proj
#undef f32

float3 ProjectReflectionPosition(float4 clip)
{
    const float3 ndc = clip.xyz / clip.w;
    return float3(ndc.xy * float2(0.5f, -0.5f) + 0.5f, ndc.z);
}

bool TraceScreenReflection(RayDesc ray, uint2 renderSize, out uint2 hitPixel)
{
    hitPixel = 0;
    const float4 origin = mul(SceneInfo.CameraInfo.ViewProjectionMatrix, float4(ray.Origin, 1));
    const float4 step = mul(SceneInfo.CameraInfo.ViewProjectionMatrix, float4(ray.Origin + ray.Direction, 1));
    if (origin.w <= 0.0f || step.w <= 0.0f)
        return false;
    const float3 p = ProjectReflectionPosition(origin);
    const float3 d = ProjectReflectionPosition(step) - p;
    bool valid;
    uint iterations;
#if defined(RT_REFLECTION_MARCH_LIMIT)
    const uint limit = RT_REFLECTION_MARCH_LIMIT;
#else
    const uint limit = 48;
#endif
    const float3 hit = FFX_SSSR_HierarchicalRaymarch(p, d, true, renderSize, 0, 0, limit, valid, iterations);
    if (!valid || iterations >= limit || any(hit.xy < 0.0f) || any(hit.xy >= 1.0f))
        return false;
#if RT_REFLECTION_STRICT
    const float thickness = 0.16f;
#else
    const float thickness = 0.4f;
#endif
#if RT_REFLECTION_STRICT
    if (any(hit.xy < 0.015f) || any(hit.xy > 0.985f))
        return false;
#endif
    if (FFX_SSSR_ValidateHit(hit, p.xy, ray.Direction, renderSize, thickness) < 0.9f)
        return false;
    hitPixel = uint2(hit.xy * renderSize);
    const float4 world = mul(SceneInfo.CameraInfo.InvViewProjectionMatrix,
        float4(hit.xy * float2(2.f, -2.f) + float2(-1.f, 1.f), DepthTexture[hitPixel].x, 1));
    const float3 delta = world.xyz / world.w - ray.Origin;
    const float alongRay = dot(delta, ray.Direction);
    return alongRay > ray.TMin && alongRay < ray.TMax &&
           length(delta - alongRay * ray.Direction) <= thickness &&
           BaseColorAlphaTexture[hitPixel].a > 0.0f;
}
#endif
#if RT_SHADOW_CLASSIFIER
StructuredBuffer<uint4> ClassifiedTiles : register(RT_TILE_LIST);
StructuredBuffer<uint> ClassifiedTileCount : register(RT_TILE_COUNT);
RWStructuredBuffer<uint> ClassifiedDispatchArgs : register(u2);
#endif
#if RT_CLASSIFIER_INLINE
Texture2D<uint> ClassifiedActiveMask : register(RT_ACTIVE_MASK);
RWTexture2D<uint> ActiveMaskOutput : register(u3);
bool RequiresShadowRays(uint2 pixel)
{
    const uint lane = (pixel.y & 3u) * 8 + (pixel.x & 7u);
    return (ClassifiedActiveMask[pixel / uint2(8, 4)] & (1u << lane)) != 0u;
}
#endif
#if RT_SHADOW_DENOISER
#if RT_SHADOW_CUSTOM == 4
Texture2D<uint> DenoisedShadow : register(RT_DENOISED_REGISTER);
#else
Texture2D<float4> DenoisedShadow : register(RT_DENOISED_REGISTER);
#endif
#elif RT_SHADOW_MASK
Texture2D<uint> ClassifiedShadowMask : register(RT_DENOISED_REGISTER);
float ReadShadowMask(uint2 pixel)
{
    const uint lane = (pixel.y & 3u) * 8 + (pixel.x & 7u);
    return (ClassifiedShadowMask[pixel / uint2(8, 4)] & (1u << lane)) ? 0.0f : 1.0f;
}
#endif
#if RT_SHADOW_MASK
RWTexture2D<uint> ShadowTileMask : register(u1);
#endif

float TraceDirectionalShadow(float3 origin, float3 direction)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.002f;
    ray.TMax = 512.0f;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_NON_OPAQUE> query;
    query.TraceRayInline(LightingTlas, RAY_FLAG_NONE, 0xff, ray);
#if RT_COMPLETE_TRIANGLE_RAY_QUERY
    // Cauldron's Vulkan AS builder emits triangles. CullNonOpaque skips shader candidates.
    query.Proceed();
#else
    while (query.Proceed()) {}
#endif
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0f : 1.0f;
}

float RayTracedDirectionalShadowBudget(float3 position, float3 normal, float3 towardLight, uint count)
{
    if (count == 0)
        return 1.0f;
    const float3 direction = normalize(towardLight);
    if (dot(normal, direction) <= 0.0f)
        return 1.0f;
    const float3 origin = position + normal * 0.008f;
    if (count == 1)
        return TraceDirectionalShadow(origin, direction);
    const float3 axis = abs(direction.y) < 0.95f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 tangent = normalize(cross(axis, direction));
    const float3 bitangent = cross(direction, tangent);
    float visibility = 0.0f;
    [loop]
    for (uint i = 0; i < count; ++i)
    {
        const float radius = 0.012f * sqrt((i + 0.5f) / count);
        float s, c;
        sincos(2.39996323f * i, s, c);
        const float3 sampleDirection = normalize(direction + radius * (c * tangent + s * bitangent));
        visibility += TraceDirectionalShadow(origin, sampleDirection);
    }
    return visibility / count;
}

float RayTracedDirectionalShadow(float3 position, float3 normal, float3 towardLight)
{
    return RayTracedDirectionalShadowBudget(position, normal, towardLight, RT_SHADOW_RAYS);
}

float3 VisibleRayReflection(float3 position, float3 normal, float smoothness, float metallic, uint2 renderSize, uint2 sourcePixel)
{
#if RT_REFLECTION_RANGE == 0
    return 0.0f;
#else
    const float weight = saturate((smoothness - 0.62f) * 2.6f) * metallic;
    if (weight <= 0.015f)
        return 0.0f;
    const float3 incident = normalize(position - SceneInfo.CameraInfo.CameraPos.xyz);
    RayDesc ray;
    ray.Origin = position + normal * 0.008f;
    ray.Direction = reflect(incident, normal);
    ray.TMin = 0.002f;
    ray.TMax = RT_REFLECTION_RANGE;
#if RT_HYBRID_REFLECTIONS
    const float3 axis = abs(normal.y) < 0.95f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 tangent = normalize(cross(axis, normal));
    const float3 bitangent = cross(normal, tangent);
    const float3 view = -incident;
    const uint hash = (sourcePixel.x * 1597334677u) ^ (sourcePixel.y * 3812015801u);
    const float2 seed = float2(hash & 65535u, hash >> 16) / 65536.f;
    const float alpha = max(0.005f, (1.f - smoothness) * (1.f - smoothness));
    const float3 halfVector = SampleGGXVNDF(float3(dot(view, tangent), dot(view, bitangent), max(1e-4f, dot(view, normal))),
        alpha, alpha, seed.x, seed.y);
    const float3 reflected = reflect(incident, tangent * halfVector.x + bitangent * halfVector.y + normal * halfVector.z);
    if (dot(reflected, normal) > 0.0f)
        ray.Direction = reflected;
    uint2 hitPixel;
    if (TraceScreenReflection(ray, renderSize, hitPixel))
        return BaseColorAlphaTexture[hitPixel].rgb * weight * 0.25f;
#endif
    RayQuery<RAY_FLAG_CULL_NON_OPAQUE> query;
    query.TraceRayInline(LightingTlas, RAY_FLAG_NONE, 0xff, ray);
#if RT_COMPLETE_TRIANGLE_RAY_QUERY
    // Cauldron's Vulkan AS builder emits triangles. CullNonOpaque skips shader candidates.
    query.Proceed();
#else
    while (query.Proceed()) {}
#endif
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
        return 0.0f;
    const float3 hit = ray.Origin + ray.Direction * query.CommittedRayT();
    const float4 clip = mul(SceneInfo.CameraInfo.ViewProjectionMatrix, float4(hit, 1));
    if (clip.w <= 0.0f)
        return 0.0f;
    const float3 ndc = clip.xyz / clip.w;
    const float2 hitUv = ndc.xy * float2(0.5f, -0.5f) + 0.5f;
    if (any(hitUv < 0.0f) || any(hitUv >= 1.0f))
        return 0.0f;
    const uint2 pixel = min(uint2(hitUv * renderSize), renderSize - 1);
    const float rasterDepth = DepthTexture[pixel].x;
    const float2 sampleNdc = (float2(pixel) + 0.5f) / renderSize * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    const float4 world = mul(SceneInfo.CameraInfo.InvViewProjectionMatrix, float4(sampleNdc, rasterDepth, 1));
    const float4 albedo = BaseColorAlphaTexture[pixel];
    if (albedo.a == 0.0f || abs(world.w) < 1e-6f || length(world.xyz / world.w - hit) > 0.4f)
        return 0.0f;
    return albedo.rgb * weight * 0.25f;
#endif
}
#endif

#define IBL_INDEX b2
#include "lightingcommon.h"
Texture2D ShadowMapTextures[MAX_SHADOW_MAP_TEXTURES_COUNT] : register(t7);

#if RT_REFLECTION_WORLD
#include "reflection_world.h"
#endif
#if RT_REFLECTION_QUEUES
#include "reflection_queues.h"
#endif

#if RT_SHADOW_SURVEY
RWStructuredBuffer<uint> ShadowRaySurvey : register(u4);

[numthreads(8, 8, 1)]
void CountShadowRaysCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = uint2(SceneInfo.UpscalerInfo.FullScreenScaleRatio.xy);
    uint eligible = 0;
    uint emitted = 0;
    if (all(id.xy < size) && BaseColorAlphaTexture[id.xy].a > 0.0f)
    {
        for (int light = 0; light < LightInfo.LightCount; ++light)
        {
            if (LightInfo.LightInfo[light].Type != 0)
                continue;
            const float3 normal = DeCompressNormals(NormalTexture[id.xy].xyz);
            const float3 direction = normalize(LightInfo.LightInfo[light].DirectionRange.xyz);
            const bool facing = dot(normal, direction) > 0.0f;
#if RT_SHADOW_CUSTOM
            eligible = facing ? 40u : 0u;
            emitted = facing ? RT_SHADOW_RAYS : 0u;
#else
            eligible = facing ? RT_SHADOW_RAYS : 0u;
            emitted = eligible;
#endif
#if RT_CLASSIFIER_INLINE
            if (!RequiresShadowRays(id.xy))
                emitted = 0u;
#endif
#if RT_SHADOW_CUSTOM == 3
            if (facing && DenoisedShadow[id.xy].x >= 2.0f)
                emitted = 40u;
#endif
            break;
        }
    }

    const uint waveEligible = WaveActiveSum(eligible);
    const uint waveEmitted = WaveActiveSum(emitted);
    if (WaveIsFirstLane() && waveEligible > 0u)
    {
        InterlockedAdd(ShadowRaySurvey[0], waveEligible);
        InterlockedAdd(ShadowRaySurvey[1], waveEmitted);
    }
}
#endif

#if RT_SHADOW_MASK
#if RT_SHADOW_CLASSIFIER
[numthreads(1, 1, 1)]
void BuildShadowDispatchCS()
{
    uint lanes = ClassifiedTileCount[0];
#if RT_CLASSIFIER_INLINE
    lanes = (lanes + 63u) / 64u;
#endif
    ClassifiedDispatchArgs[0] = min(lanes, 1024u);
    ClassifiedDispatchArgs[1] = (lanes + 1023u) / 1024u;
    ClassifiedDispatchArgs[2] = 1u;
}
#if RT_CLASSIFIER_INLINE
[numthreads(64, 1, 1)]
void ScatterShadowTilesCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    const uint index = (group.y * 1024u + group.x) * 64u + lane;
    if (index >= ClassifiedTileCount[0])
        return;
    const uint4 item = ClassifiedTiles[index];
    const uint2 tile = uint2(item.x & 0xffffu, item.x >> 16);
#if RT_CLASSIFIER_GUARD == 2
    uint2 dimensions;
    ActiveMaskOutput.GetDimensions(dimensions.x, dimensions.y);
    const int2 first = max(int2(tile) - 1, 0);
    const int2 last = min(int2(tile) + 1, int2(dimensions) - 1);
    for (int y = first.y; y <= last.y; ++y)
        for (int x = first.x; x <= last.x; ++x)
            InterlockedOr(ActiveMaskOutput[int2(x, y)], 0xffffffffu);
#elif RT_CLASSIFIER_GUARD == 1
    ActiveMaskOutput[tile] = 0xffffffffu;
#else
    ActiveMaskOutput[tile] = item.y;
#endif
}
#endif
#endif

[numthreads(8, 4, 1)]
void TraceShadowMaskCS(uint3 pixel : SV_DispatchThreadID, uint3 tile : SV_GroupID, uint lane : SV_GroupIndex)
{
    const uint2 size = uint2(SceneInfo.UpscalerInfo.FullScreenScaleRatio.xy);
#if RT_SHADOW_CLASSIFIER
    const uint tileIndex = tile.y * 1024u + tile.x;
    if (tileIndex >= ClassifiedTileCount[0])
        return;
    const uint4 item = ClassifiedTiles[tileIndex];
    tile.xy = uint2(item.x & 0xffffu, item.x >> 16);
    pixel.xy = tile.xy * uint2(8, 4) + uint2(lane & 7, lane >> 3);
    const bool active = (item.y & (1u << lane)) != 0;
#else
    const bool active = true;
#endif
    bool occluded = false;
    if (all(pixel.xy < size))
    {
        const float depth = DepthTexture[pixel.xy].x;
        if (!active)
            occluded = true;
        else if (BaseColorAlphaTexture[pixel.xy].a > 0.0f)
        {
            for (int light = 0; light < LightInfo.LightCount; ++light)
            {
                if (LightInfo.LightInfo[light].Type != 0)
                    continue;
                const float3 normal = DeCompressNormals(NormalTexture[pixel.xy].xyz);
                const float3 direction = normalize(LightInfo.LightInfo[light].DirectionRange.xyz);
                if (dot(normal, direction) > 0.0f)
                {
                    const float2 uv = GetUV(pixel.xy, 1.0f / float2(size));
                    const float4 world = mul(SceneInfo.CameraInfo.InvViewProjectionMatrix,
                        float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), depth, 1));
#if RT_SHADOW_CENTER_RAY
                    const float visibility = RayTracedDirectionalShadow(world.xyz / world.w, normal,
                        LightInfo.LightInfo[light].DirectionRange.xyz);
#else
                    const float3 axis = abs(direction.y) < 0.95f ? float3(0, 1, 0) : float3(1, 0, 0);
                    const float3 tangent = normalize(cross(axis, direction));
                    const float3 bitangent = cross(direction, tangent);
                    const uint hash = (pixel.x * 1597334677u) ^ (pixel.y * 3812015801u);
                    const float2 samplePoint = frac(float2(hash & 65535u, hash >> 16) / 65536.0f
                        + float(ShadowSampleFrame % 256u) * float2(0.75487766f, 0.56984029f));
                    float s, c;
                    sincos(6.28318531f * samplePoint.x, s, c);
                    const float3 ray = normalize(direction + 0.012f * sqrt(samplePoint.y) * (c * tangent + s * bitangent));
                    const float visibility = TraceDirectionalShadow(world.xyz / world.w + 0.008f * normal, ray);
#endif
                    occluded = visibility == 0.0f;
                }
                break;
            }
        }
    }
    // As in the SDK sample, one 32-thread group fits in one RDNA wave.
    const uint occludedPixels = WaveActiveBitOr(occluded ? (1u << lane) : 0u);
    if (lane == 0)
#if RT_SHADOW_CLASSIFIER
        ShadowTileMask[tile.xy] &= occludedPixels;
#else
        ShadowTileMask[tile.xy] = occludedPixels;
#endif
}
#endif



//--------------------------------------------------------------------------------------
// Helpers
//--------------------------------------------------------------------------------------

// Rescales the UV of a fullscreen quad
// Use this in the pixel shader to correctly sample the fullscreen texture
float2 RescaleUVForUpscaler(float2 uv)
{
    return uv / SceneInfo.UpscalerInfo.FullScreenScaleRatio.zw;
}

//--------------------------------------------------------------------------------------
#if RT_SHADOW_CUSTOM
#include "shadow_reconstruction.h"
#endif

// Main function
//--------------------------------------------------------------------------------------
[numthreads(NUM_THREAD_X, NUM_THREAD_Y, 1)]
void MainCS(uint3 dtID : SV_DispatchThreadID)
{
#if RT_LIGHTING
    const uint2 renderSize = uint2(SceneInfo.UpscalerInfo.FullScreenScaleRatio.xy);
    if (any(dtID.xy >= renderSize))
        return;
#endif
    // Will return 0-1 based on pixel pos and current resolution setting
    float2 uv = GetUV(dtID.xy, 1.f / SceneInfo.UpscalerInfo.FullScreenScaleRatio.xy);

    // Account for upscaler
    uv *= SceneInfo.UpscalerInfo.FullScreenScaleRatio.zw;

    // Gather PBR info
    PBRPixelInfo pixelInfo;

    // BaseColor + Alpha
    pixelInfo.pixelBaseColorAlpha = BaseColorAlphaTexture[dtID.xy];

    // early out if nothing was written here
    if (!pixelInfo.pixelBaseColorAlpha.a)
        return;

    // Normal + --
    // In the Gbuffer, normals are stored in the compresed [0, 1] range. We're expanding that range back to [-1, 1]
    pixelInfo.pixelNormal = float4(DeCompressNormals(NormalTexture[dtID.xy].xyz), 0.0f);

    // Object space Ambient Occlusion, roughness and metallic
    pixelInfo.pixelAoRoughnessMetallic = AoRoughnessMetallicTexture[dtID.xy].rgb;

    // Depth
#if RT_LIGHTING
    float pixelDepth = DepthTexture[dtID.xy].x;
#else
    float pixelDepth = DepthTexture.SampleLevel(SamPointClamp, uv, 0).x;
#endif

    // Coordinates
    // Used by the PBRLighting function to determine when to use the screenspace shadow texture to shade the current pixel
    pixelInfo.pixelCoordinates = uint4(dtID.xy, uint(LightInfo.bUseScreenSpaceShadowMap), 0);

    // TODO: Check this and put it in a common libary if good
    // Reverse project depth back to world space
    float4 projPosition = float4(RescaleUVForUpscaler(uv) * float2(2.f, -2.0f) + float2(-1.f, 1.f),
                                 pixelDepth,
                                 1.f); // Construct a projection position

    pixelInfo.pixelWorldPos = mul(SceneInfo.CameraInfo.InvViewProjectionMatrix, projPosition);
    pixelInfo.pixelWorldPos /= pixelInfo.pixelWorldPos.w;

    // TODO: Check this and put it in a common libary if good

    float3 lightingColor = PBRLighting(pixelInfo, ShadowMapTextures); // Do the lighting
#if RT_LIGHTING
#if RT_REFLECTION_QUEUES
    lightingColor += CompositeQueuedReflection(dtID.xy, pixelInfo.pixelWorldPos.xyz, pixelInfo.pixelNormal.xyz,
        pixelInfo.pixelBaseColorAlpha.rgb, sqrt(pixelInfo.pixelAoRoughnessMetallic.g), pixelInfo.pixelAoRoughnessMetallic.b);
    lightingColor = max(0.0f, lightingColor);
#elif RT_REFLECTION_WORLD
    lightingColor += ShadeWorldReflection(pixelInfo.pixelWorldPos.xyz, pixelInfo.pixelNormal.xyz,
        pixelInfo.pixelBaseColorAlpha.rgb, sqrt(pixelInfo.pixelAoRoughnessMetallic.g),
        pixelInfo.pixelAoRoughnessMetallic.b, renderSize, dtID.xy);
    lightingColor = max(0.0f, lightingColor);
#else
    lightingColor += VisibleRayReflection(pixelInfo.pixelWorldPos.xyz, pixelInfo.pixelNormal.xyz,
                                           1.0f - sqrt(pixelInfo.pixelAoRoughnessMetallic.g),
                                           pixelInfo.pixelAoRoughnessMetallic.b, renderSize, dtID.xy);
#endif
#endif

    ColorTarget[dtID.xy] = float4(lightingColor, 1.f);
}
