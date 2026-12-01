// Shadow visibility stays continuous across the ray and reconstruction passes.
#if RT_SHADOW_COMPACT
[[vk::image_format("unknown")]]
#endif
RWTexture2D<float> ShadowVisibilityOutput : register(u5);
#if RT_SHADOW_CUSTOM > 1
Texture2D<float> ShadowVisibility : register(RT_SHADOW_VISIBILITY_REGISTER);
#if RT_SHADOW_CUSTOM == 3 && (RT_SHADOW_RAYS < 40 || RT_SHADOW_RECHECK_CLASSIFIED)
bool NeedsShadowRefinement(uint2 pixel, uint2 size, float center)
{
    if (center > 0.0f && center < 1.0f)
        return true;
    const int2 offsets[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    [loop]
    for (int step = 1; step <= RT_SHADOW_REFINE_RADIUS; ++step)
    {
        [unroll]
        for (uint i = 0; i < 4u; ++i)
        {
            const int2 tap = clamp(int2(pixel) + offsets[i] * step, 0, int2(size) - 1);
            if (ShadowVisibility[tap] == center)
                continue;
            const float depth = DepthTexture[pixel].x;
            if (abs(DepthTexture[tap].x - depth) > max(abs(depth), 1e-4f) * 0.01f)
                continue;
            if (dot(DeCompressNormals(NormalTexture[pixel].xyz), DeCompressNormals(NormalTexture[tap].xyz)) > 0.95f)
                return true;
        }
    }
    return false;
}
#endif

#if RT_SHADOW_CUSTOM == 4
Texture2D<uint> PreviousShadow : register(RT_SHADOW_HISTORY_REGISTER);
Texture2D<float3> ShadowMotion : register(RT_SHADOW_MOTION_REGISTER);
RWTexture2D<uint> ReconstructedShadow : register(u6);
#else
RWTexture2D<float> ReconstructedShadow : register(u6);
#endif
#endif
#if RT_CLASSIFIER_INLINE
Texture2D<uint> ClassifierVisibility : register(RT_CLASSIFIED_HIT_REGISTER);
#endif

bool ShadowSampleSurface(uint2 pixel, out float3 origin, out float3 direction)
{
    origin = 0.0f;
    direction = 0.0f;
    if (!BaseColorAlphaTexture[pixel].a)
        return false;
    for (int light = 0; light < LightInfo.LightCount; ++light)
    {
        if (LightInfo.LightInfo[light].Type != 0)
            continue;
        direction = normalize(LightInfo.LightInfo[light].DirectionRange.xyz);
        const float3 normal = DeCompressNormals(NormalTexture[pixel].xyz);
        if (dot(normal, direction) <= 0.0f)
            return false;
        const float2 uv = GetUV(pixel, rcp(SceneInfo.UpscalerInfo.FullScreenScaleRatio.xy));
        const float4 world = mul(SceneInfo.CameraInfo.InvViewProjectionMatrix,
            float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), DepthTexture[pixel].x, 1));
        origin = world.xyz / world.w + 0.008f * normal;
        return true;
    }
    return false;
}

float3 ShadowTangent(float3 direction)
{
    return normalize(cross(abs(direction.y) < 0.95f ? float3(0, 1, 0) : float3(1, 0, 0), direction));
}

float TraceShadowDisk(float3 origin, float3 direction, float3 tangent, float3 bitangent, uint index, uint count)
{
    float s, c;
    sincos(2.39996323f * index, s, c);
    const float radius = 0.012f * sqrt((index + 0.5f) / count);
    return TraceDirectionalShadow(origin, normalize(direction + radius * (c * tangent + s * bitangent)));
}

[numthreads(8, 8, 1)]
void TraceShadowVisibilityCS(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(SceneInfo.UpscalerInfo.FullScreenScaleRatio.xy)))
        return;
#if RT_CLASSIFIER_INLINE
    if (!RequiresShadowRays(id.xy))
    {
        const uint lane = (id.x & 7u) + ((id.y & 3u) << 3);
        const uint mask = ClassifierVisibility[id.xy / uint2(8, 4)];
        ShadowVisibilityOutput[id.xy] = (mask & (1u << lane)) ? 0.0f : 1.0f;
        return;
    }
#endif
    float3 origin, direction;
    if (!ShadowSampleSurface(id.xy, origin, direction))
    {
        ShadowVisibilityOutput[id.xy] = 1.0f;
        return;
    }
    const float3 tangent = ShadowTangent(direction);
    const float3 bitangent = cross(direction, tangent);
#if RT_SHADOW_CUSTOM != 3 && RT_SHADOW_RAYS == 1
    // Same sequence and phase as the original binary-mask producer.
    const uint hash = (id.x * 1597334677u) ^ (id.y * 3812015801u);
    const float2 samplePoint = frac(float2(hash & 65535u, hash >> 16) / 65536.0f
        + float(ShadowSampleFrame % 256u) * float2(0.75487766f, 0.56984029f));
    float s, c;
    sincos(6.28318531f * samplePoint.x, s, c);
    const float3 ray = normalize(direction + 0.012f * sqrt(samplePoint.y) * (c * tangent + s * bitangent));
    ShadowVisibilityOutput[id.xy] = TraceDirectionalShadow(origin, ray);
#else
    float sum = 0.0f;
    [loop]
    for (uint i = 0; i < RT_SHADOW_RAYS; ++i)
    {
#if RT_SHADOW_CUSTOM == 3
        sum += TraceShadowDisk(origin, direction, tangent, bitangent, i * 40u / RT_SHADOW_RAYS, 40u);
#else
        sum += TraceShadowDisk(origin, direction, tangent, bitangent, i, RT_SHADOW_RAYS);
#endif
    }
    ShadowVisibilityOutput[id.xy] = sum / RT_SHADOW_RAYS;
#endif
}

#if RT_SHADOW_CUSTOM > 1
#if RT_SHADOW_CUSTOM == 4
float ShadowViewDepth(uint2 pixel, float depth, uint2 size)
{
    const float2 ndc = GetUV(pixel, rcp(float2(size))) * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    const float4 view = mul(SceneInfo.CameraInfo.InvProjectionMatrix, float4(ndc, depth, 1.0f));
    return max(0.001f, abs(view.z / view.w));
}

uint StoreShadowHistory(float value, float depth)
{
    return f32tof16(value) | (f32tof16(log2(depth)) << 16);
}
#endif

[numthreads(8, 8, 1)]
void ReconstructShadowVisibilityCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = uint2(SceneInfo.UpscalerInfo.FullScreenScaleRatio.xy);
    if (any(id.xy >= size))
        return;
    const float center = ShadowVisibility[id.xy];
#if RT_SHADOW_CUSTOM == 4
    if (!BaseColorAlphaTexture[id.xy].a)
    {
        ReconstructedShadow[id.xy] = StoreShadowHistory(1.0f, 1e6f);
        return;
    }
    const float viewDepth = ShadowViewDepth(id.xy, DepthTexture[id.xy].x, size);
#endif
#if RT_CLASSIFIER_INLINE && !RT_SHADOW_RECHECK_CLASSIFIED
    if (!RequiresShadowRays(id.xy))
    {
#if RT_SHADOW_CUSTOM == 4
        ReconstructedShadow[id.xy] = StoreShadowHistory(center, viewDepth);
#else
        ReconstructedShadow[id.xy] = center;
#endif
        return;
    }
#endif
#if RT_SHADOW_CUSTOM == 3
#if RT_SHADOW_RAYS < 40 || RT_SHADOW_RECHECK_CLASSIFIED
    float3 origin, direction;
    if (NeedsShadowRefinement(id.xy, size, center) && ShadowSampleSurface(id.xy, origin, direction))
    {
        const float3 tangent = ShadowTangent(direction);
        const float3 bitangent = cross(direction, tangent);
#if RT_SHADOW_RECHECK_CLASSIFIED
        const uint sampled = RequiresShadowRays(id.xy) ? RT_SHADOW_RAYS : 0u;
#else
        const uint sampled = RT_SHADOW_RAYS;
#endif
        float visibility = round(center * sampled);
        [loop]
        for (uint i = 0u; i < 40u; ++i)
        {
            const uint before = (i * sampled + 39u) / 40u;
            const uint after = ((i + 1u) * sampled + 39u) / 40u;
            if (before == after)
                visibility += TraceShadowDisk(origin, direction, tangent, bitangent, i, 40u);
        }
        float refined = visibility / 40.0f;
#if RT_SHADOW_SURVEY
        refined += 2.0f;
#endif
        ReconstructedShadow[id.xy] = refined;
        return;
    }
#endif
    ReconstructedShadow[id.xy] = center;
#else
    const bool mixed = center > 0.0f && center < 1.0f;
#if RT_SHADOW_CUSTOM == 2 && RT_SHADOW_RAYS > 1
    if (!mixed)
    {
        ReconstructedShadow[id.xy] = center;
        return;
    }
#endif
    const float depth = DepthTexture[id.xy].x;
    const float3 normal = DeCompressNormals(NormalTexture[id.xy].xyz);
    const int2 offsets[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    float sum = center * 4.0f;
    float weights = 4.0f;
#if RT_SHADOW_CUSTOM == 4
    float lower = center;
    float upper = center;
#endif
    bool uncertain = mixed;
    [unroll]
    for (uint i = 0; i < 4u; ++i)
    {
        const int2 tap = clamp(int2(id.xy) + offsets[i], 0, int2(size) - 1);
        const float value = ShadowVisibility[tap];
        if (value == center)
        {
            sum += center;
            weights += 1.0f;
            continue;
        }
        if (abs(DepthTexture[tap].x - depth) <= max(abs(depth), 1e-4f) * 0.01f &&
            dot(normal, DeCompressNormals(NormalTexture[tap].xyz)) > 0.95f)
        {
            sum += value;
            weights += 1.0f;
            uncertain = true;
#if RT_SHADOW_CUSTOM == 4
            lower = min(lower, value);
            upper = max(upper, value);
#endif
        }
    }
#if RT_SHADOW_CUSTOM == 2
    ReconstructedShadow[id.xy] = sum / weights;
#elif RT_SHADOW_CUSTOM == 4
    float filtered = sum / weights;
    if (uncertain && ShadowHistoryValid)
    {
        const float3 motion = ShadowMotion[id.xy];
        const int2 previousPixel = int2(floor(float2(id.xy) + 0.5f + motion.xy * float2(size)));
        const float expectedDepth = viewDepth - motion.z;
        if (all(previousPixel >= 0) && all(previousPixel < int2(size)) && expectedDepth > 0.001f)
        {
            const uint history = PreviousShadow[previousPixel];
            const float historyLogDepth = f16tof32(history >> 16);
            if (abs(historyLogDepth - log2(expectedDepth)) < 0.016f)
            {
                const float historyShadow = clamp(f16tof32(history & 0xffffu), lower, upper);
                filtered = lerp(filtered, historyShadow, RT_SHADOW_RAYS == 1 ? 0.50f : 0.25f);
            }
        }
    }
    ReconstructedShadow[id.xy] = StoreShadowHistory(filtered, viewDepth);
#endif
#endif
}
#endif
