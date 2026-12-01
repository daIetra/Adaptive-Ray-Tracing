Texture2D<float> SourceDepth : register(t0);
RWTexture2D<float> TargetDepth : register(u0);

[numthreads(8, 8, 1)]
void MainCS(uint3 id : SV_DispatchThreadID)
{
    uint2 size;
    TargetDepth.GetDimensions(size.x, size.y);
    if (any(id.xy >= size))
        return;
    uint2 sourceSize;
    SourceDepth.GetDimensions(sourceSize.x, sourceSize.y);
    const uint2 first = id.xy * 2;
    const uint2 end = min(first + uint2(2, 2) + uint2((id.xy + 1 == size) & ((sourceSize & 1u) != 0)), sourceSize);
    float depth = SourceDepth[first];
    for (uint y = first.y; y < end.y; ++y)
        for (uint x = first.x; x < end.x; ++x)
#if INVERTED_DEPTH
            depth = max(depth, SourceDepth[uint2(x, y)]);
#else
            depth = min(depth, SourceDepth[uint2(x, y)]);
#endif
    TargetDepth[id.xy] = depth;
}
