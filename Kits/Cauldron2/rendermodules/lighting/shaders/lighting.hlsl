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
#if RT_SHADOW_CLASSIFIER
StructuredBuffer<uint4> ClassifiedTiles : register(RT_TILE_LIST);
StructuredBuffer<uint> ClassifiedTileCount : register(RT_TILE_COUNT);
#endif
#if RT_SHADOW_DENOISER
Texture2D<float4> DenoisedShadow : register(RT_DENOISED_REGISTER);
#elif RT_SHADOW_CLASSIFIER
Texture2D<uint> ClassifiedShadowMask : register(RT_DENOISED_REGISTER);
float ReadShadowMask(uint2 pixel)
{
    const uint lane = (pixel.y & 3u) * 8 + (pixel.x & 7u);
    return (ClassifiedShadowMask[pixel / uint2(8, 4)] & (1u << lane)) ? 0.0f : 1.0f;
}
#endif
#if RT_SHADOW_DENOISER || RT_SHADOW_CLASSIFIER
RWTexture2D<uint> ShadowTileMask : register(u1);
#endif
#if RT_SHADOW_DENOISER
RWTexture2D<float> ShadowDepth : register(u2);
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
    while (query.Proceed()) {}
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0f : 1.0f;
}

float RayTracedDirectionalShadow(float3 position, float3 normal, float3 towardLight)
{
#if RT_SHADOW_RAYS == 0
    return 1.0f;
#else
    const float3 direction = normalize(towardLight);
    if (dot(normal, direction) <= 0.0f)
        return 1.0f;
    const float3 origin = position + normal * 0.008f;
#if RT_SHADOW_RAYS == 1
    return TraceDirectionalShadow(origin, direction);
#else
    const float3 axis = abs(direction.y) < 0.95f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 tangent = normalize(cross(axis, direction));
    const float3 bitangent = cross(direction, tangent);
    float visibility = 0.0f;
    [loop]
    for (uint i = 0; i < RT_SHADOW_RAYS; ++i)
    {
        const float radius = 0.012f * sqrt((i + 0.5f) / RT_SHADOW_RAYS);
        float s, c;
        sincos(2.39996323f * i, s, c);
        const float3 sampleDirection = normalize(direction + radius * (c * tangent + s * bitangent));
        visibility += TraceDirectionalShadow(origin, sampleDirection);
    }
    return visibility / RT_SHADOW_RAYS;
#endif
#endif
}

float3 VisibleRayReflection(float3 position, float3 normal, float smoothness, float metallic, uint2 renderSize)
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
    RayQuery<RAY_FLAG_CULL_NON_OPAQUE> query;
    query.TraceRayInline(LightingTlas, RAY_FLAG_NONE, 0xff, ray);
    while (query.Proceed()) {}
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

#if RT_SHADOW_DENOISER || RT_SHADOW_CLASSIFIER
groupshared uint OccludedPixels;

[numthreads(8, 4, 1)]
void TraceShadowMaskCS(uint3 pixel : SV_DispatchThreadID, uint3 tile : SV_GroupID, uint lane : SV_GroupIndex)
{
    const uint2 size = uint2(SceneInfo.UpscalerInfo.FullScreenScaleRatio.xy);
#if RT_SHADOW_CLASSIFIER
    const uint tileIndex = tile.y * ((size.x + 7) / 8) + tile.x;
    if (tileIndex >= ClassifiedTileCount[0])
        return;
    const uint4 item = ClassifiedTiles[tileIndex];
    tile.xy = uint2(item.x & 0xffffu, item.x >> 16);
    pixel.xy = tile.xy * uint2(8, 4) + uint2(lane & 7, lane >> 3);
    const bool active = (item.y & (1u << lane)) != 0;
#else
    const bool active = true;
#endif
    if (lane == 0)
        OccludedPixels = 0;
    GroupMemoryBarrierWithGroupSync();
    if (all(pixel.xy < size))
    {
        const float depth = DepthTexture[pixel.xy].x;
#if RT_SHADOW_DENOISER && !RT_SHADOW_CLASSIFIER
        ShadowDepth[pixel.xy] = depth;
#endif
        if (!active)
            InterlockedOr(OccludedPixels, 1u << lane);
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
                    const float2 uv = (float2(pixel.xy) + 0.5f) / size;
                    const float4 world = mul(SceneInfo.CameraInfo.InvViewProjectionMatrix,
                        float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), depth, 1));
                    const float3 axis = abs(direction.y) < 0.95f ? float3(0, 1, 0) : float3(1, 0, 0);
                    const float3 tangent = normalize(cross(axis, direction));
                    const float3 bitangent = cross(direction, tangent);
                    const uint hash = (pixel.x * 1597334677u) ^ (pixel.y * 3812015801u);
                    const float2 samplePoint = frac(float2(hash & 65535u, hash >> 16) / 65536.0f
                        + float(ShadowSampleFrame % 256u) * float2(0.75487766f, 0.56984029f));
                    float s, c;
                    sincos(6.28318531f * samplePoint.x, s, c);
                    const float3 ray = normalize(direction + 0.012f * sqrt(samplePoint.y) * (c * tangent + s * bitangent));
                    if (TraceDirectionalShadow(world.xyz / world.w + 0.008f * normal, ray) == 0.0f)
                        InterlockedOr(OccludedPixels, 1u << lane);
                }
                break;
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane == 0)
#if RT_SHADOW_CLASSIFIER
        ShadowTileMask[tile.xy] &= OccludedPixels;
#else
        ShadowTileMask[tile.xy] = OccludedPixels;
#endif
}
#endif

#if RT_SHADOW_DENOISER && RT_SHADOW_CLASSIFIER
[numthreads(8, 4, 1)]
void CopyShadowDepthCS(uint3 pixel : SV_DispatchThreadID)
{
    if (all(pixel.xy < uint2(SceneInfo.UpscalerInfo.FullScreenScaleRatio.xy)))
        ShadowDepth[pixel.xy] = DepthTexture[pixel.xy].x;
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
    lightingColor += VisibleRayReflection(pixelInfo.pixelWorldPos.xyz, pixelInfo.pixelNormal.xyz,
                                           1.0f - sqrt(pixelInfo.pixelAoRoughnessMetallic.g),
                                           pixelInfo.pixelAoRoughnessMetallic.b, renderSize);
#endif

    ColorTarget[dtID.xy] = float4(lightingColor, 1.f);
}
