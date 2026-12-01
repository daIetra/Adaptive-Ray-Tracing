#include "shadow_denoiser.h"

#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include <FidelityFX/host/ffx_denoiser.h>
#include <FidelityFX/host/ffx_classifier.h>

#include <cstring>
#include <iterator>
#include <memory>
#include <new>

namespace
{
    struct ShadowMarkers
    {
        cauldron::legacy_vk::ShadowDenoiserMarker callback;
        void* payload;
        FfxScheduleGpuJobFunc schedule;
        uint32_t pass = 0;
    };
    thread_local ShadowMarkers* markers = nullptr;

    FfxErrorCode ScheduleShadowJob(FfxInterface* backend, const FfxGpuJobDescription* job)
    {
        static constexpr const wchar_t* labels[] = {
            L"AMD denoiser prepare mask", L"AMD denoiser reproject and classify",
            L"AMD denoiser filter 0", L"AMD denoiser filter 1", L"AMD denoiser filter 2"
        };
        if (!markers->callback || job->jobType != FFX_GPU_JOB_COMPUTE || markers->pass >= std::size(labels))
            return markers->schedule(backend, job);
        auto named = *job;
        wcscpy_s(named.jobLabel, labels[markers->pass++]);
        return markers->schedule(backend, &named);
    }

    void VKAPI_CALL BeginShadowMarker(VkCommandBuffer, const VkDebugUtilsLabelEXT* label)
    {
        if (markers && markers->callback)
            markers->callback(markers->payload, label->pLabelName);
    }

    void VKAPI_CALL EndShadowMarker(VkCommandBuffer)
    {
        if (markers && markers->callback)
            markers->callback(markers->payload, nullptr);
    }

    PFN_vkVoidFunction VKAPI_CALL GetLegacyDeviceProc(VkDevice device, const char* name)
    {
        const auto address = vkGetDeviceProcAddr(device, name);
        if (!address && std::strcmp(name, "vkGetBufferMemoryRequirements2KHR") == 0)
            return vkGetDeviceProcAddr(device, "vkGetBufferMemoryRequirements2");
        return address;
    }

    PFN_vkVoidFunction VKAPI_CALL GetShadowDeviceProc(VkDevice device, const char* name)
    {
        if (std::strcmp(name, "vkCmdBeginDebugUtilsLabelEXT") == 0)
            return reinterpret_cast<PFN_vkVoidFunction>(BeginShadowMarker);
        if (std::strcmp(name, "vkCmdEndDebugUtilsLabelEXT") == 0)
            return reinterpret_cast<PFN_vkVoidFunction>(EndShadowMarker);
        return GetLegacyDeviceProc(device, name);
    }

    struct Context
    {
        FfxDenoiserContext effect{};
        std::unique_ptr<unsigned char[]> scratch;
        FfxScheduleGpuJobFunc schedule = nullptr;
    };

    struct ClassifierContext
    {
        FfxClassifierContext effect{};
        std::unique_ptr<unsigned char[]> scratch;
    };

    FfxResource Translate(const cauldron::legacy_vk::Image& image, FfxResourceStates state)
    {
        return ffxGetResourceVK(image.handle, ffxGetImageResourceDescriptionVK(image.handle, image.createInfo),
                                L"Cauldron shadow denoiser image", state);
    }

    FfxResource Translate(const cauldron::legacy_vk::Buffer& buffer)
    {
        auto description = ffxGetBufferResourceDescriptionVK(buffer.handle, buffer.createInfo);
        description.stride = buffer.stride;
        return ffxGetResourceVK(buffer.handle, description, L"Cauldron shadow classifier buffer", FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    }
}

extern "C" __declspec(dllexport) uint32_t CauldronCreateShadowDenoiser(
    VkDevice device, VkPhysicalDevice physicalDevice, uint32_t width, uint32_t height, bool invertedDepth, void** result)
{
    *result = nullptr;
    auto context = std::unique_ptr<Context>(new (std::nothrow) Context{});
    if (!context)
        return FFX_ERROR_OUT_OF_MEMORY;
    const auto bytes = ffxGetScratchMemorySizeVK(physicalDevice, FFX_DENOISER_CONTEXT_COUNT);
    context->scratch.reset(new (std::nothrow) unsigned char[bytes]{});
    if (!context->scratch)
        return FFX_ERROR_OUT_OF_MEMORY;
    VkDeviceContext vkContext{device, physicalDevice, GetShadowDeviceProc};
    FfxDenoiserContextDescription setup{};
    const auto error = ffxGetInterfaceVK(&setup.backendInterface, ffxGetDeviceVK(&vkContext),
        context->scratch.get(), bytes, FFX_DENOISER_CONTEXT_COUNT);
    if (error != FFX_OK)
        return error;
    context->schedule = setup.backendInterface.fpScheduleGpuJob;
    setup.backendInterface.fpScheduleGpuJob = [](FfxInterface* backend, const FfxGpuJobDescription* job) {
        return ScheduleShadowJob(backend, job);
    };
    setup.flags = FFX_DENOISER_SHADOWS | (invertedDepth ? FFX_DENOISER_ENABLE_DEPTH_INVERTED : 0);
    setup.windowSize = {width, height};
    ShadowMarkers scope{nullptr, nullptr, context->schedule};
    auto* previous = markers;
    markers = &scope;
    const auto status = ffxDenoiserContextCreate(&context->effect, &setup);
    markers = previous;
    if (status == FFX_OK)
        *result = context.release();
    return status;
}

extern "C" __declspec(dllexport) void CauldronDestroyShadowDenoiser(void* handle)
{
    auto context = std::unique_ptr<Context>(static_cast<Context*>(handle));
    if (context)
    {
        ShadowMarkers scope{nullptr, nullptr, context->schedule};
        auto* previous = markers;
        markers = &scope;
        ffxDenoiserContextDestroy(&context->effect);
        markers = previous;
    }
}

extern "C" __declspec(dllexport) uint32_t CauldronDispatchProfiledShadowDenoiser(
    void* handle, const cauldron::legacy_vk::ShadowFrame& frame,
    cauldron::legacy_vk::ShadowDenoiserMarker callback, void* payload)
{
    auto* context = static_cast<Context*>(handle);
    ShadowMarkers scope{callback, payload, context->schedule};
    auto* previous = markers;
    markers = &scope;
    FfxDenoiserShadowsDispatchDescription dispatch{};
    dispatch.commandList = ffxGetCommandListVK(frame.commandBuffer);
    dispatch.hitMaskResults = Translate(frame.hitMask, FFX_RESOURCE_STATE_GENERIC_READ);
    dispatch.depth = Translate(frame.depth, FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dispatch.velocity = Translate(frame.motionVectors, FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dispatch.normal = Translate(frame.normals, FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dispatch.shadowMaskOutput = Translate(frame.output, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    dispatch.motionVectorScale[0] = 1.f;
    dispatch.motionVectorScale[1] = 1.f;
    dispatch.normalsUnpackMul = 2.f;
    dispatch.normalsUnpackAdd = -1.f;
    dispatch.depthSimilaritySigma = 1.f;
    dispatch.frameIndex = frame.frame;
    std::memcpy(&dispatch.eye, frame.eye, sizeof(dispatch.eye));
    std::memcpy(dispatch.projectionInverse, frame.projectionInverse, sizeof(dispatch.projectionInverse));
    std::memcpy(dispatch.reprojectionMatrix, frame.reprojection, sizeof(dispatch.reprojectionMatrix));
    std::memcpy(dispatch.viewProjectionInverse, frame.viewProjectionInverse, sizeof(dispatch.viewProjectionInverse));
    const auto result = ffxDenoiserContextDispatchShadows(&context->effect, &dispatch);
    markers = previous;
    return result;
}

extern "C" __declspec(dllexport) uint32_t CauldronDispatchShadowDenoiser(void* handle, const cauldron::legacy_vk::ShadowFrame& frame)
{
    return CauldronDispatchProfiledShadowDenoiser(handle, frame, nullptr, nullptr);
}

extern "C" __declspec(dllexport) uint32_t CauldronCreateShadowClassifier(
    VkDevice device, VkPhysicalDevice physicalDevice, uint32_t width, uint32_t height, bool invertedDepth, void** result)
{
    *result = nullptr;
    auto context = std::unique_ptr<ClassifierContext>(new (std::nothrow) ClassifierContext{});
    if (!context)
        return FFX_ERROR_OUT_OF_MEMORY;
    const auto bytes = ffxGetScratchMemorySizeVK(physicalDevice, FFX_CLASSIFIER_CONTEXT_COUNT);
    context->scratch.reset(new (std::nothrow) unsigned char[bytes]{});
    if (!context->scratch)
        return FFX_ERROR_OUT_OF_MEMORY;
    VkDeviceContext vkContext{device, physicalDevice, GetLegacyDeviceProc};
    FfxClassifierContextDescription setup{};
    const auto interfaceStatus = ffxGetInterfaceVK(&setup.backendInterface, ffxGetDeviceVK(&vkContext),
        context->scratch.get(), bytes, FFX_CLASSIFIER_CONTEXT_COUNT);
    if (interfaceStatus != FFX_OK)
        return interfaceStatus;
    setup.flags = FFX_CLASSIFIER_SHADOW | FFX_CLASSIFIER_CLASSIFY_BY_CASCADES |
                  (invertedDepth ? FFX_CLASSIFIER_ENABLE_DEPTH_INVERTED : 0);
    setup.resolution = {width, height};
    const auto status = ffxClassifierContextCreate(&context->effect, &setup);
    if (status == FFX_OK)
        *result = context.release();
    return status;
}

extern "C" __declspec(dllexport) void CauldronDestroyShadowClassifier(void* handle)
{
    auto context = std::unique_ptr<ClassifierContext>(static_cast<ClassifierContext*>(handle));
    if (context)
        ffxClassifierContextDestroy(&context->effect);
}

extern "C" __declspec(dllexport) uint32_t CauldronDispatchShadowClassifier(void* handle, const cauldron::legacy_vk::ClassifierFrame& frame)
{
    FfxClassifierShadowDispatchDescription dispatch{};
    dispatch.commandList = ffxGetCommandListVK(frame.commandBuffer);
    dispatch.depth = Translate(frame.depth, FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dispatch.normals = Translate(frame.normals, FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dispatch.rayHitTexture = Translate(frame.hitMask, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    dispatch.workQueue = Translate(frame.tiles);
    dispatch.workQueueCount = Translate(frame.tileCount);
    dispatch.normalsUnPackMul = 2.f;
    dispatch.normalsUnPackAdd = -1.f;
    dispatch.sunSizeLightSpace = 0.012f;
    dispatch.bRejectLitPixels = true;
    dispatch.blockerOffset = 0.0005f;
    dispatch.cascadeCount = frame.cascadeCount;
    dispatch.cascadeSize = frame.cascadeSize;
    for (uint32_t i = 0; i < frame.cascadeCount; ++i)
        dispatch.shadowMaps[i] = Translate(frame.cascades[i], FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    std::memcpy(&dispatch.lightDir, frame.lightDirection, sizeof(dispatch.lightDir));
    std::memcpy(dispatch.cascadeScale, frame.cascadeScale, sizeof(dispatch.cascadeScale));
    std::memcpy(dispatch.cascadeOffset, frame.cascadeOffset, sizeof(dispatch.cascadeOffset));
    std::memcpy(dispatch.viewToWorld, frame.viewToWorld, sizeof(dispatch.viewToWorld));
    std::memcpy(dispatch.lightView, frame.lightView, sizeof(dispatch.lightView));
    std::memcpy(dispatch.inverseLightView, frame.inverseLightView, sizeof(dispatch.inverseLightView));
    return ffxClassifierContextShadowDispatch(&static_cast<ClassifierContext*>(handle)->effect, &dispatch);
}
