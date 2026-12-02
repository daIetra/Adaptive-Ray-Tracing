#include "reflection_denoiser.h"

#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include <FidelityFX/host/ffx_denoiser.h>

#include <cstring>
#include <memory>

namespace
{
    struct Context
    {
        FfxDenoiserContext effect{};
        std::unique_ptr<unsigned char[]> scratch;
    };
    struct Markers { cauldron::legacy_vk::ShadowDenoiserMarker callback; void* data; };
    thread_local const Markers* markers = nullptr;

    void VKAPI_CALL Begin(VkCommandBuffer, const VkDebugUtilsLabelEXT* label)
    {
        if (markers && markers->callback) markers->callback(markers->data, label->pLabelName);
    }

    void VKAPI_CALL End(VkCommandBuffer)
    {
        if (markers && markers->callback) markers->callback(markers->data, nullptr);
    }

    PFN_vkVoidFunction VKAPI_CALL Resolve(VkDevice device, const char* name)
    {
        if (std::strcmp(name, "vkCmdBeginDebugUtilsLabelEXT") == 0) return reinterpret_cast<PFN_vkVoidFunction>(Begin);
        if (std::strcmp(name, "vkCmdEndDebugUtilsLabelEXT") == 0) return reinterpret_cast<PFN_vkVoidFunction>(End);
        const auto address = vkGetDeviceProcAddr(device, name);
        if (!address && std::strcmp(name, "vkGetBufferMemoryRequirements2KHR") == 0)
            return vkGetDeviceProcAddr(device, "vkGetBufferMemoryRequirements2");
        return address;
    }

    FfxResource Translate(const cauldron::legacy_vk::Image& image, FfxResourceStates state)
    {
        return ffxGetResourceVK(image.handle, ffxGetImageResourceDescriptionVK(image.handle, image.createInfo),
            L"Cauldron HSR denoiser image", state);
    }

    FfxResource Translate(const cauldron::legacy_vk::Buffer& buffer, FfxResourceStates state)
    {
        auto description = ffxGetBufferResourceDescriptionVK(buffer.handle, buffer.createInfo);
        description.stride = buffer.stride;
        return ffxGetResourceVK(buffer.handle, description, L"Cauldron HSR denoiser buffer", state);
    }
}

#if defined(CAULDRON_REFLECTION_2D_TILES)
extern "C" __declspec(dllexport) void CauldronReflectionDenoiserTileHeader() {}
#endif

extern "C" __declspec(dllexport) uint32_t CauldronCreateReflectionDenoiserWithNormalFormat(
    VkDevice device, VkPhysicalDevice physicalDevice, uint32_t width, uint32_t height, bool invertedDepth,
    VkFormat normalFormat, void** result)
{
    *result = nullptr;
    auto context = std::make_unique<Context>();
    const auto bytes = ffxGetScratchMemorySizeVK(physicalDevice, FFX_DENOISER_CONTEXT_COUNT);
    context->scratch = std::make_unique<unsigned char[]>(bytes);
    VkDeviceContext vkContext{device, physicalDevice, Resolve};
    FfxDenoiserContextDescription setup{};
    const auto status = ffxGetInterfaceVK(&setup.backendInterface, ffxGetDeviceVK(&vkContext),
        context->scratch.get(), bytes, FFX_DENOISER_CONTEXT_COUNT);
    if (status != FFX_OK) return status;
    setup.flags = FFX_DENOISER_REFLECTIONS | (invertedDepth ? FFX_DENOISER_ENABLE_DEPTH_INVERTED : 0);
    setup.windowSize = {width, height};
    setup.normalsHistoryBufferFormat = ffxGetSurfaceFormatVK(normalFormat);
    const auto created = ffxDenoiserContextCreate(&context->effect, &setup);
    if (created == FFX_OK) *result = context.release();
    return created;
}

extern "C" __declspec(dllexport) void CauldronDestroyReflectionDenoiser(void* handle)
{
    const auto context = std::unique_ptr<Context>(static_cast<Context*>(handle));
    if (context) ffxDenoiserContextDestroy(&context->effect);
}

extern "C" __declspec(dllexport) uint32_t CauldronDispatchReflectionDenoiser(
    void* handle, const cauldron::legacy_vk::ReflectionFrame& frame,
    cauldron::legacy_vk::ShadowDenoiserMarker callback, void* data)
{
    FfxDenoiserReflectionsDispatchDescription dispatch{};
    dispatch.commandList = ffxGetCommandListVK(frame.commandBuffer);
    dispatch.depthHierarchy = Translate(frame.depth, FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dispatch.motionVectors = Translate(frame.motion, FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dispatch.normal = Translate(frame.normals, FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dispatch.radianceA = Translate(frame.radiance, FFX_RESOURCE_STATE_COMPUTE_READ);
    dispatch.radianceB = Translate(frame.history, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    dispatch.varianceA = Translate(frame.varianceA, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    dispatch.varianceB = Translate(frame.varianceB, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    dispatch.extractedRoughness = Translate(frame.roughness, FFX_RESOURCE_STATE_COMPUTE_READ);
    dispatch.output = Translate(frame.output, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    dispatch.denoiserTileList = Translate(frame.tiles, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    dispatch.indirectArgumentsBuffer = Translate(frame.arguments, FFX_RESOURCE_STATE_INDIRECT_ARGUMENT);
    dispatch.renderSize = {frame.width, frame.height};
    dispatch.motionVectorScale = {1.f, 1.f};
    dispatch.normalsUnpackMul = 2.f;
    dispatch.normalsUnpackAdd = -1.f;
    dispatch.roughnessThreshold = 0.76f * 0.76f;
    dispatch.temporalStabilityFactor = 0.8f;
    dispatch.frameIndex = frame.frame;
    dispatch.reset = frame.frame == 0;
    std::memcpy(dispatch.invProjection, frame.invProjection, sizeof(dispatch.invProjection));
    std::memcpy(dispatch.invView, frame.invView, sizeof(dispatch.invView));
    std::memcpy(dispatch.prevViewProjection, frame.previousViewProjection, sizeof(dispatch.prevViewProjection));
    const Markers scope{callback, data};
    markers = &scope;
    const auto result = ffxDenoiserContextDispatchReflections(&static_cast<Context*>(handle)->effect, &dispatch);
    markers = nullptr;
    return result;
}
