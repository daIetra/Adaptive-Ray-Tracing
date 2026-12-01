#pragma once

#include <vulkan/vulkan.h>

namespace cauldron::legacy_vk
{
    struct Image
    {
        VkImage handle;
        VkImageCreateInfo createInfo;
    };

    struct ShadowFrame
    {
        VkCommandBuffer commandBuffer;
        Image hitMask;
        Image depth;
        Image motionVectors;
        Image normals;
        Image output;
        float eye[3];
        uint32_t frame;
        float projectionInverse[16];
        float reprojection[16];
        float viewProjectionInverse[16];
    };

    using CreateShadowDenoiser = uint32_t (*)(VkDevice, VkPhysicalDevice, uint32_t, uint32_t, bool, void**);
    using DestroyShadowDenoiser = void (*)(void*);
    using DispatchShadowDenoiser = uint32_t (*)(void*, const ShadowFrame&);
    using ShadowDenoiserMarker = void (*)(void*, const char*);
    using DispatchProfiledShadowDenoiser = uint32_t (*)(void*, const ShadowFrame&, ShadowDenoiserMarker, void*);

    struct Buffer
    {
        VkBuffer handle;
        VkBufferCreateInfo createInfo;
        uint32_t stride;
    };

    struct ClassifierFrame
    {
        VkCommandBuffer commandBuffer;
        Image depth;
        Image normals;
        Image hitMask;
        Buffer tiles;
        Buffer tileCount;
        Image cascades[4];
        uint32_t cascadeCount;
        float cascadeSize;
        float cascadeScale[4][4];
        float cascadeOffset[4][4];
        float lightDirection[3];
        float viewToWorld[16];
        float lightView[16];
        float inverseLightView[16];
    };

    using CreateShadowClassifier = CreateShadowDenoiser;
    using DestroyShadowClassifier = DestroyShadowDenoiser;
    using DispatchShadowClassifier = uint32_t (*)(void*, const ClassifierFrame&);
}
