RWStructuredBuffer<uint> ReflectionCounts : register(u7);
RWStructuredBuffer<uint> ReflectionActive : register(u8);
#if RT_HYBRID_REFLECTIONS && !RT_REFLECTION_FUSED
RWStructuredBuffer<uint> ReflectionMisses : register(u9);
#endif
RWStructuredBuffer<uint> ReflectionIndirect : register(u10);
[[vk::image_format("unknown")]] RWTexture2D<float4> ReflectionRaw : register(u11);
Texture2D<float4> ReflectionResult : register(RT_REFLECTION_RESULT_SLOT);
#if RT_REFLECTION_DENOISE
[[vk::image_format("unknown")]] RWTexture2D<float> ReflectionRoughness : register(u12);
RWStructuredBuffer<uint> ReflectionFilterTiles : register(u13);
RWStructuredBuffer<uint> ReflectionFilterArgs : register(u14);
[[vk::image_format("unknown")]] RWTexture2D<float> ReflectionFilterDepth : register(u15);
groupshared uint reflectionTileActive;
#endif

uint2 ReflectionRenderSize() { return uint2(SceneInfo.UpscalerInfo.FullScreenScaleRatio.xy); }
uint PackReflectionPixel(uint2 pixel) { return pixel.x | (pixel.y << 16); }
uint2 UnpackReflectionPixel(uint packed) { return uint2(packed & 0xffffu, packed >> 16); }
uint ReflectionLane(uint3 group, uint lane) { return (group.x + group.y * 1024u) * 64u + lane; }

struct ReflectionPixel
{
    float3 position, normal, view, weight;
    float roughness;
};

ReflectionPixel LoadReflectionGeometry(uint2 pixel, float roughness)
{
    const float2 uv = (float2(pixel) + 0.5f) / ReflectionRenderSize();
    const float4 world = mul(SceneInfo.CameraInfo.InvViewProjectionMatrix,
        float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), DepthTexture[pixel].x, 1));
    ReflectionPixel input;
    input.position = world.xyz / world.w;
    input.normal = DeCompressNormals(NormalTexture[pixel].xyz);
    input.view = normalize(SceneInfo.CameraInfo.CameraPos.xyz - input.position);
    input.roughness = roughness;
    input.weight = 0.0f;
    return input;
}

ReflectionPixel LoadReflectionPixel(uint2 pixel)
{
    const float2 pbr = AoRoughnessMetallicTexture[pixel].gb;
    ReflectionPixel input = LoadReflectionGeometry(pixel, sqrt(saturate(pbr.x)));
    input.weight = ReflectionWeight(input.normal, input.view, BaseColorAlphaTexture[pixel].rgb, input.roughness, pbr.y);
    return input;
}

#if RT_REFLECTION_ADAPTIVE_SCREEN
bool ProbeAdaptiveReflection(RayDesc ray, float roughness, uint2 size, out float4 result)
{
    result = 0.0f;
    // Wide lobes are unlikely to justify a screen probe. A depth plane can
    // only be crossed by a ray progressing away from the camera.
    if (roughness >= 0.44f)
        return false;

    const float4x4 viewProjection = SceneInfo.CameraInfo.ViewProjectionMatrix;
    const float4 origin = mul(viewProjection, float4(ray.Origin, 1));
    const float4 direction = mul(viewProjection, float4(ray.Direction, 0));
    if (origin.w <= 0.0f || origin.w + direction.w <= 0.0f)
        return false;

    // The projected differential has a common scale in xyz. Normalizing by
    // the dominant pixel axis cancels that scale and avoids a second projection.
    const float3 originNdc = origin.xyz / origin.w;
    const float3 differential = direction.xyz - originNdc * direction.w;
#if RT_INVERTED_DEPTH
    const float away = -1.0f;
    const float farDepth = 0.0f;
#else
    const float away = 1.0f;
    const float farDepth = 1.0f;
#endif
    const float depthAdvance = away * differential.z;
    const float2 pixelDelta = differential.xy * float2(0.5f, -0.5f) * size;
    const float pixelAdvance = max(abs(pixelDelta.x), abs(pixelDelta.y));
    if (depthAdvance <= 0.0f || pixelAdvance < 1e-4f)
        return false;

    const float inverseAdvance = rcp(pixelAdvance);
    const float2 pixelStep = pixelDelta * inverseAdvance;
    const float depthStep = depthAdvance * inverseAdvance;
    const bool smooth = roughness < 0.28f;
    const uint budget = smooth && abs(direction.w) > 0.3f ? 4u : 2u;
    const float spacing = smooth ? 3.0f : 5.0f;
    const float2 startPixel = (originNdc.xy * float2(0.5f, -0.5f) + 0.5f) * size;
    const float2 edge = 0.015f * size;
    float offset = spacing;

    [loop]
    for (uint probe = 0; probe < budget; ++probe)
    {
        const float2 samplePosition = startPixel + offset * pixelStep;
        if (any(samplePosition < edge) || any(samplePosition >= size - edge))
            return false;
        const uint2 pixel = uint2(samplePosition);
        const float depth = DepthTexture[pixel].x;
        const float surfaceAdvance = away * (depth - originNdc.z);
        if (depth == farDepth || surfaceAdvance <= 0.0f)
            return false;
        const float remaining = surfaceAdvance - offset * depthStep;
        // A foreground blocker or a missed crossing cannot be validated.
        if (remaining < -depthStep)
            return false;
        if (remaining > spacing * depthStep)
        {
            offset += remaining > (2.0f * spacing) * depthStep ? 2.0f * spacing : spacing;
            continue;
        }

        if (remaining > depthStep)
            return false;

        const float4 albedo = BaseColorAlphaTexture[pixel];
        const float3 normal = DeCompressNormals(NormalTexture[pixel].xyz);
        if (albedo.a <= 0.0f || dot(normal, ray.Direction) >= 0.0f)
            return false;
        const float2 uv = (float2(pixel) + 0.5f) / size;
        const float4 world = mul(SceneInfo.CameraInfo.InvViewProjectionMatrix,
            float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), depth, 1));
        const float3 position = world.xyz / world.w;
        const float3 displacement = position - ray.Origin;
        const float along = dot(displacement, ray.Direction);
        const float3 error = displacement - along * ray.Direction;
        const float tolerance = 0.022f;
        if (along <= ray.TMin || along >= ray.TMax || dot(error, error) > tolerance * tolerance)
            return false;

        const float2 pbr = AoRoughnessMetallicTexture[pixel].gb;
        const float3 radiance = ShadeReflectionSurface(position, normal, -ray.Direction,
            albedo.rgb, pbr.y, sqrt(pbr.x), 0.0f);
        result = float4(max(radiance, 0.0f), along);
        return true;
    }
    return false;
}

[numthreads(8, 8, 1)]
void TraceAdaptiveReflectionCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = ReflectionRenderSize();
    if (any(id.xy >= size))
        return;

    float4 result = 0.0f;
    bool active = false;
    bool hardware = false;
    uint flags = 0;
    const float4 albedo = BaseColorAlphaTexture[id.xy];
    const float2 pbr = AoRoughnessMetallicTexture[id.xy].gb;
    if (albedo.a > 0.0f && pbr.x < 0.76f * 0.76f)
    {
        const float roughness = sqrt(saturate(pbr.x));
        const float fade = 1.0f - smoothstep(0.52f, 0.76f, roughness);
        const float3 f0 = lerp(MinReflectance.xxx, albedo.rgb, pbr.y);
        const float peak = max(f0.r, max(f0.g, f0.b));
        const float threshold = 0.015f;
        const float tolerance = 0.00001f;
        if (fade * max(peak, 1.0f) >= threshold - tolerance)
        {
            const ReflectionPixel input = LoadReflectionGeometry(id.xy, roughness);
            if (fade * min(peak, 1.0f) > threshold + tolerance)
                active = true;
            else
            {
                const float3 weight = ReflectionWeight(input.normal, input.view, albedo.rgb, roughness, pbr.y);
                active = max(weight.r, max(weight.g, weight.b)) >= threshold;
            }
            if (active)
            {
                const float3 direction = MakeReflectionDirection(input.normal, input.view, roughness, id.xy, 0);
                const RayDesc ray = CreateWorldReflectionRay(input.position, input.normal, direction);
                hardware = !ProbeAdaptiveReflection(ray, roughness, size, result);
                if (hardware)
                {
                    float distance;
                    const float3 radiance = TraceWorldReflection(ray, roughness, distance, flags);
                    result = float4(max(radiance, 0.0f), distance);
                }
            }
        }
    }
    ReflectionRaw[id.xy] = result;
#if RT_REFLECTION_SURVEY
    const uint count = WaveActiveCountBits(active);
    const uint hardwareCount = WaveActiveCountBits(hardware);
    const uint hits = WaveActiveCountBits((flags & 1u) != 0u);
    const uint offscreen = WaveActiveCountBits((flags & 2u) != 0u);
    const uint shaded = WaveActiveCountBits((flags & 4u) != 0u);
    if (count && WaveIsFirstLane())
    {
        InterlockedAdd(ReflectionCounts[0], count);
        InterlockedAdd(ReflectionCounts[1], hardwareCount);
        InterlockedAdd(ReflectionCounts[2], hits);
        InterlockedAdd(ReflectionCounts[3], offscreen);
        InterlockedAdd(ReflectionCounts[5], shaded);
    }
#endif
}
#endif

[numthreads(8, 8, 1)]
void ClassifyReflectionPixelsCS(uint3 id : SV_DispatchThreadID, uint thread : SV_GroupIndex, uint3 group : SV_GroupID)
{
#if RT_REFLECTION_DENOISE
    if (thread == 0) reflectionTileActive = 0;
    GroupMemoryBarrierWithGroupSync();
#endif
    const bool valid = all(id.xy < ReflectionRenderSize());
    bool active = false;
    if (valid)
    {
        ReflectionRaw[id.xy] = 0.0f;
#if RT_REFLECTION_DENOISE
        ReflectionRoughness[id.xy] = AoRoughnessMetallicTexture[id.xy].g;
        ReflectionFilterDepth[id.xy] = DepthTexture[id.xy].x;
#endif
        const float4 albedo = BaseColorAlphaTexture[id.xy];
        const float2 pbr = AoRoughnessMetallicTexture[id.xy].gb;
        if (albedo.a > 0.0f && pbr.x < 0.76f * 0.76f)
        {
            const float3 weight = LoadReflectionPixel(id.xy).weight;
            active = max(weight.r, max(weight.g, weight.b)) >= 0.015f;
        }
    }
    const uint count = WaveActiveCountBits(active);
    const uint lane = WavePrefixCountBits(active);
    uint first = 0;
    if (count && WaveIsFirstLane())
        InterlockedAdd(ReflectionCounts[0], count, first);
    first = WaveReadLaneFirst(first);
    if (active) ReflectionActive[first + lane] = PackReflectionPixel(id.xy);
#if RT_REFLECTION_DENOISE
    if (count && WaveIsFirstLane()) InterlockedOr(reflectionTileActive, 1u);
    GroupMemoryBarrierWithGroupSync();
    if (thread == 0 && reflectionTileActive)
    {
        uint index;
        InterlockedAdd(ReflectionCounts[4], 1u, index);
        ReflectionFilterTiles[index + RT_REFLECTION_TILE_HEADER] = PackReflectionPixel(group.xy * 8u);
    }
#endif
}

void SetReflectionArguments(uint offset, uint count)
{
    const uint groups = (count + 63u) / 64u;
    ReflectionIndirect[offset] = min(groups, 1024u);
    ReflectionIndirect[offset + 1] = (groups + 1023u) / 1024u;
    ReflectionIndirect[offset + 2] = 1u;
}

[numthreads(1, 1, 1)]
void PrepareReflectionIndirectCS()
{
    SetReflectionArguments(0, ReflectionCounts[0]);
    SetReflectionArguments(3, ReflectionCounts[1]);
#if RT_REFLECTION_DENOISE
#if RT_REFLECTION_TILE_HEADER
    const uint tiles = ReflectionCounts[4];
    ReflectionFilterTiles[0] = tiles;
    ReflectionFilterArgs[3] = min(tiles, 256u);
    ReflectionFilterArgs[4] = (tiles + 255u) / 256u;
#else
    ReflectionFilterArgs[3] = min(65535u, ReflectionCounts[4]);
    ReflectionFilterArgs[4] = 1u;
#endif
    ReflectionFilterArgs[5] = 1u;
#endif
}

#if RT_HYBRID_REFLECTIONS && !RT_REFLECTION_FUSED
[numthreads(64, 1, 1)]
void IntersectReflectionScreenCS(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    const uint lane = ReflectionLane(group, thread);
    bool failed = false;
    uint packed = 0;
    if (lane < ReflectionCounts[0])
    {
        packed = ReflectionActive[lane];
        const uint2 pixel = UnpackReflectionPixel(packed);
        const ReflectionPixel input = LoadReflectionPixel(pixel);
        const float3 direction = MakeReflectionDirection(input.normal, input.view, input.roughness, pixel, 0);
        const RayDesc ray = CreateWorldReflectionRay(input.position, input.normal, direction);
        const uint2 size = ReflectionRenderSize();
        uint2 hitPixel;
        failed = !TraceScreenReflection(ray, size, hitPixel);
        if (!failed)
        {
            float distance;
            const float3 color = ShadeScreenReflection(hitPixel, size, ray, distance);
            ReflectionRaw[pixel] = float4(max(color, 0.0f), distance);
        }
    }
    const uint count = WaveActiveCountBits(failed);
    const uint listLane = WavePrefixCountBits(failed);
    uint first = 0;
    if (count && WaveIsFirstLane())
        InterlockedAdd(ReflectionCounts[1], count, first);
    first = WaveReadLaneFirst(first);
    if (failed) ReflectionMisses[first + listLane] = packed;
}
#endif

[numthreads(64, 1, 1)]
void IntersectReflectionWorldCS(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    const uint lane = ReflectionLane(group, thread);
#if RT_HYBRID_REFLECTIONS && !RT_REFLECTION_FUSED
    if (lane >= ReflectionCounts[1]) return;
    const uint2 pixel = UnpackReflectionPixel(ReflectionMisses[lane]);
#else
    if (lane >= ReflectionCounts[0]) return;
    const uint2 pixel = UnpackReflectionPixel(ReflectionActive[lane]);
#endif
    const ReflectionPixel input = LoadReflectionPixel(pixel);
    float4 color = 0.0f;
    uint hits = 0, offscreen = 0, hardware = 0, shaded = 0;
    [loop]
    for (uint sampleIndex = 0; sampleIndex < RT_REFLECTION_SAMPLES; ++sampleIndex)
    {
        const float3 direction = MakeReflectionDirection(input.normal, input.view, input.roughness, pixel, sampleIndex);
        const RayDesc ray = CreateWorldReflectionRay(input.position, input.normal, direction);
        float distance;
        uint flags;
        float3 radiance;
#if RT_REFLECTION_FUSED
        uint2 screenPixel;
        bool tryScreen = true;
#if RT_REFLECTION_SELECTIVE
        // Prioritize world visibility for strong mirror-like paths.
        tryScreen = input.roughness > 0.26f || max(input.weight.r, max(input.weight.g, input.weight.b)) < 0.45f;
#endif
        if (tryScreen && TraceScreenReflection(ray, ReflectionRenderSize(), screenPixel))
        {
            radiance = ShadeScreenReflection(screenPixel, ReflectionRenderSize(), ray, distance);
            flags = 0;
        }
        else
#endif
        {
            radiance = TraceWorldReflection(ray, input.roughness, distance, flags);
            ++hardware;
        }
        color += float4(max(radiance, 0.0f), distance);
        hits += (flags & 1u) != 0;
        offscreen += (flags & 2u) != 0;
        shaded += (flags & 4u) != 0;
    }
    ReflectionRaw[pixel] = color / RT_REFLECTION_SAMPLES;
#if RT_REFLECTION_SURVEY
    const uint hitCount = WaveActiveSum(hits), offscreenCount = WaveActiveSum(offscreen);
    const uint shadedCount = WaveActiveSum(shaded);
#if RT_REFLECTION_FUSED
    const uint hardwareCount = WaveActiveSum(hardware);
#endif
    if (WaveIsFirstLane())
    {
        InterlockedAdd(ReflectionCounts[2], hitCount);
        InterlockedAdd(ReflectionCounts[3], offscreenCount);
        InterlockedAdd(ReflectionCounts[5], shadedCount);
#if RT_REFLECTION_FUSED
        InterlockedAdd(ReflectionCounts[1], hardwareCount);
#endif
    }
#endif
}

float3 CompositeQueuedReflection(uint2 pixel, float3 position, float3 normal, float3 albedo, float roughness, float metallic)
{
    const float4 result = ReflectionResult[pixel];
#if RT_REFLECTION_ADAPTIVE_SCREEN
    if (result.w <= 0.0f) return 0.0f;
#endif
    const float3 view = normalize(SceneInfo.CameraInfo.CameraPos.xyz - position);
    const float3 weight = ReflectionWeight(normal, view, albedo, roughness, metallic);
#if RT_REFLECTION_DENOISE
    if (max(weight.r, max(weight.g, weight.b)) < 0.015f) return 0.0f;
#elif !RT_REFLECTION_ADAPTIVE_SCREEN
    if (result.w <= 0.0f) return 0.0f;
#endif
    return weight * (result.rgb - ReflectionEnvironment(reflect(-view, normal), roughness));
}
