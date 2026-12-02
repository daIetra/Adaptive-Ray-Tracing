#pragma once

#include "shadow_denoiser.h"

namespace cauldron::legacy_vk
{
    struct ReflectionFrame
    {
        VkCommandBuffer commandBuffer;
        Image depth, motion, normals, radiance, history, varianceA, varianceB, roughness, output;
        Buffer tiles, arguments;
        float invProjection[16], invView[16], previousViewProjection[16];
        uint32_t width, height, frame;
    };
    using DispatchReflectionDenoiser = uint32_t (*)(void*, const ReflectionFrame&, ShadowDenoiserMarker, void*);
    using CreateReflectionDenoiser = uint32_t (*)(VkDevice, VkPhysicalDevice, uint32_t, uint32_t, bool, VkFormat, void**);
}
