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

#include "lightingRenderModule.h"
#include "../../framework/render/pipelineobject.h"
#include "../../framework/render/profiler.h"
#include "../../framework/render/shadowmapresourcepool.h"
#include "../../framework/render/parameterset.h"
#include "../../framework/core/contentmanager.h"
#include "../../framework/core/framework.h"
#include "../../framework/core/loaders/textureloader.h"
#include "../../framework/core/scene.h"
#include "../../framework/core/uimanager.h"
#include "../../framework/shaders/surfacerendercommon.h"
#include "../../framework/render/rasterview.h"
#include "../../framework/render/device.h"
#include "../../framework/render/dynamicresourcepool.h"
#include "../../framework/render/profiler.h"
#if defined(_VK)
#include "legacy_vk/shadow_denoiser.h"
#include "../../framework/core/components/cameracomponent.h"
#include "../../framework/core/components/lightcomponent.h"
#include "../../framework/render/vk/commandlist_vk.h"
#include "../../framework/render/vk/device_vk.h"
#include "../../framework/render/vk/gpuresource_vk.h"
#include "../../framework/render/vk/pipelinedesc_vk.h"
#include "../../framework/render/vk/rtresources_vk.h"
#include <Windows.h>
#include <array>
#endif

using namespace cauldron;
using namespace std::experimental;

constexpr uint32_t g_NumThreadX = 8;
constexpr uint32_t g_NumThreadY = 8;

#if defined(_VK)
#include "reflectionmaterials_vk.h"
#include "reflectionfilter_vk.h"
#include "reflectionqueues_vk.h"

struct LightingRenderModule::VkShadowSurvey
{
    static constexpr VkDeviceSize bytes = 2 * sizeof(uint32_t);
    const Buffer* counters = nullptr;
    PipelineObject* pipeline = nullptr;
    VkBuffer readback = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    VmaAllocationInfo info{};
    const uint32_t target;
    bool recorded = false;

    explicit VkShadowSurvey(uint32_t frame) : target(frame)
    {
        BufferDesc desc{};
        desc.Type = BufferType::Data;
        desc.Flags = ResourceFlags::AllowUnorderedAccess;
        desc.Name = L"Shadow classifier ray survey";
        desc.Stride = sizeof(uint32_t);
        desc.Size = static_cast<uint32_t>(bytes);
        counters = GetDynamicResourcePool()->CreateBuffer(&desc, ResourceState::CopyDest);
        VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buffer.size = bytes;
        buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo memory{};
        memory.usage = VMA_MEMORY_USAGE_AUTO;
        memory.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        const auto status = vmaCreateBuffer(GetDevice()->GetImpl()->GetVmaAllocator(), &buffer, &memory,
                                            &readback, &allocation, &info);
        CauldronAssert(ASSERT_CRITICAL, status == VK_SUCCESS && info.pMappedData, L"Cannot allocate shadow survey readback");
    }

    ~VkShadowSurvey()
    {
        auto allocator = GetDevice()->GetImpl()->GetVmaAllocator();
        if (recorded)
        {
            GetDevice()->FlushAllCommandQueues();
            if (vmaInvalidateAllocation(allocator, allocation, 0, VK_WHOLE_SIZE) == VK_SUCCESS)
            {
                uint32_t counts[2]{};
                memcpy(counts, info.pMappedData, sizeof(counts));
                CAUDRON_LOG_INFO(L"Shadow ray survey frame=%u eligible=%u emitted=%u avoided=%u first directional light",
                                 target, counts[0], counts[1], counts[0] - counts[1]);
            }
        }
        if (allocation)
            vmaDestroyBuffer(allocator, readback, allocation);
        delete pipeline;
    }

    void Execute(CommandList* commands, ParameterSet* sets, uint32_t groupsX, uint32_t groupsY)
    {
        if (recorded || GetFramework()->GetBenchmarkSimulationFrame() != target)
            return;
        GPUScopedProfileCapture marker(commands, L"FidelityFX shadow ray survey");
        auto* resource = counters->GetResource();
        const auto buffer = resource->GetImpl()->GetBuffer();
        const auto cmd = commands->GetImpl()->VKCmdBuffer();
        vkCmdFillBuffer(cmd, buffer, 0, bytes, 0);
        auto write = Barrier::Transition(resource, ResourceState::CopyDest, ResourceState::UnorderedAccess);
        ResourceBarrier(commands, 1, &write);
        sets->Bind(commands, pipeline);
        SetPipelineState(commands, pipeline);
        Dispatch(commands, groupsX, groupsY, 1);
        auto copy = Barrier::Transition(resource, ResourceState::UnorderedAccess, ResourceState::CopySource);
        ResourceBarrier(commands, 1, &copy);
        const VkBufferCopy region{0, 0, bytes};
        vkCmdCopyBuffer(cmd, buffer, readback, 1, &region);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
        recorded = true;
    }
};

struct LightingRenderModule::VkReflectionHierarchy
{
    static constexpr uint32_t mipCount = 6;
    RootSignature* root = nullptr;
    PipelineObject* reduce = nullptr;
    const Texture* texture = nullptr;
    std::array<ParameterSet*, mipCount> parameters{};

    explicit VkReflectionHierarchy(const Texture* source)
    {
        const auto& res = GetFramework()->GetResolutionInfo();
        const auto desc = TextureDesc::Tex2D(L"FidelityFX reflection depth hierarchy", ResourceFormat::R32_FLOAT,
            res.RenderWidth / 2, res.RenderHeight / 2, 1, mipCount, ResourceFlags::AllowUnorderedAccess);
        const auto read = ResourceState::NonPixelShaderResource | ResourceState::PixelShaderResource;
        texture = GetDynamicResourcePool()->CreateTexture(&desc, read,
            [](TextureDesc& resized, uint32_t, uint32_t, uint32_t w, uint32_t h) {
                resized.Width = w / 2;
                resized.Height = h / 2;
            });
        RootSignatureDesc signature;
        signature.AddTextureSRVSet(0, ShaderBindStage::Compute, 1);
        signature.AddTextureUAVSet(0, ShaderBindStage::Compute, 1);
        root = RootSignature::CreateRootSignature(L"FidelityFX reflection hierarchy bindings", signature);
        DefineList defines;
        defines.emplace(L"INVERTED_DEPTH", GetConfig()->InvertedDepth ? L"1" : L"0");
        auto shader = ShaderBuildDesc::Compute(L"fidelityfx_depth_pyramid.hlsl", L"MainCS", ShaderModel::SM6_0, &defines);
        PipelineDesc pipeline;
        pipeline.SetRootSignature(root);
        pipeline.AddShaderDesc(shader);
        reduce = PipelineObject::CreatePipelineObject(L"FidelityFX reflection hierarchy", pipeline);
        for (uint32_t mip = 0; mip < mipCount; ++mip)
        {
            parameters[mip] = ParameterSet::CreateParameterSet(root);
            parameters[mip]->SetTextureSRV(mip ? texture : source, ViewDimension::Texture2D, 0,
                                          mip ? static_cast<int32_t>(mip - 1) : 0);
            parameters[mip]->SetTextureUAV(texture, ViewDimension::Texture2D, 0, mip);
        }
    }

    ~VkReflectionHierarchy()
    {
        for (auto* set : parameters)
            delete set;
        delete reduce;
        delete root;
    }

    void Execute(CommandList* commands, uint32_t w, uint32_t h)
    {
        GPUScopedProfileCapture marker(commands, L"FidelityFX reflection depth hierarchy");
        const auto read = ResourceState::NonPixelShaderResource | ResourceState::PixelShaderResource;
        const auto write = ResourceState::UnorderedAccess;
        for (uint32_t mip = 0; mip < mipCount; ++mip)
        {
            auto begin = Barrier::Transition(texture->GetResource(), read, write, mip);
            ResourceBarrier(commands, 1, &begin);
            parameters[mip]->Bind(commands, reduce);
            SetPipelineState(commands, reduce);
            Dispatch(commands, DivideRoundingUp(w >> (mip + 1), 8u), DivideRoundingUp(h >> (mip + 1), 8u), 1);
            auto end = Barrier::Transition(texture->GetResource(), write, read, mip);
            ResourceBarrier(commands, 1, &end);
        }
    }
};

struct LightingRenderModule::VkShadowDenoiser
{
    HMODULE library = nullptr;
    legacy_vk::CreateShadowDenoiser create = nullptr;
    legacy_vk::DestroyShadowDenoiser destroy = nullptr;
    legacy_vk::DispatchShadowDenoiser dispatch = nullptr;
    legacy_vk::DispatchProfiledShadowDenoiser dispatchProfiled = nullptr;
    legacy_vk::CreateShadowClassifier createClassifier = nullptr;
    legacy_vk::DestroyShadowClassifier destroyClassifier = nullptr;
    legacy_vk::DispatchShadowClassifier dispatchClassifier = nullptr;
    void* context = nullptr;
    void* classifier = nullptr;
    PipelineObject* trace = nullptr;
    PipelineObject* buildDispatch = nullptr;
    PipelineObject* traceVisibility = nullptr;
    PipelineObject* reconstruct = nullptr;
    const Texture* hitMask = nullptr;
    const Texture* motion = nullptr;
    const Texture* output = nullptr;
    const Texture* activeMask = nullptr;
    const Texture* visibility = nullptr;
    std::array<const Texture*, 2> history{};
    const Buffer* tiles = nullptr;
    const Buffer* tileCount = nullptr;
    const Buffer* dispatchArgs = nullptr;
    bool useDenoiser = false;
    bool useClassifier = false;
    uint32_t frame = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t historyWidth = 0;
    uint32_t historyHeight = 0;
    uint32_t historyIndex = 0;
    uint32_t historyResetFrame = 0;

    ~VkShadowDenoiser()
    {
        delete trace;
        delete buildDispatch;
        delete traceVisibility;
        delete reconstruct;
        if (classifier)
            destroyClassifier(classifier);
        if (context)
            destroy(context);
        if (library)
            FreeLibrary(library);
    }

    void Init(bool denoise, bool classify, bool classifyInline, int custom, bool compact)
    {
        useDenoiser = denoise;
        useClassifier = classify;
        if (useDenoiser || useClassifier)
        {
            library = LoadLibraryExW(L"CauldronFidelityFXShadowVulkan.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
            CauldronAssert(ASSERT_CRITICAL, library, L"Missing CauldronFidelityFXShadowVulkan.dll");
        }
        if (useDenoiser)
        {
            create = reinterpret_cast<legacy_vk::CreateShadowDenoiser>(GetProcAddress(library, "CauldronCreateShadowDenoiser"));
            destroy = reinterpret_cast<legacy_vk::DestroyShadowDenoiser>(GetProcAddress(library, "CauldronDestroyShadowDenoiser"));
            dispatch = reinterpret_cast<legacy_vk::DispatchShadowDenoiser>(GetProcAddress(library, "CauldronDispatchShadowDenoiser"));
            dispatchProfiled = reinterpret_cast<legacy_vk::DispatchProfiledShadowDenoiser>(
                GetProcAddress(library, "CauldronDispatchProfiledShadowDenoiser"));
            CauldronAssert(ASSERT_CRITICAL, create && destroy && dispatch, L"Invalid FidelityFX shadow denoiser bridge");
        }
        if (useClassifier)
        {
            createClassifier = reinterpret_cast<legacy_vk::CreateShadowClassifier>(GetProcAddress(library, "CauldronCreateShadowClassifier"));
            destroyClassifier = reinterpret_cast<legacy_vk::DestroyShadowClassifier>(GetProcAddress(library, "CauldronDestroyShadowClassifier"));
            dispatchClassifier = reinterpret_cast<legacy_vk::DispatchShadowClassifier>(GetProcAddress(library, "CauldronDispatchShadowClassifier"));
            CauldronAssert(ASSERT_CRITICAL, createClassifier && destroyClassifier && dispatchClassifier, L"Invalid FidelityFX shadow classifier bridge");
        }

        const auto makeTexture = [](const wchar_t* name, ResourceFormat format, uint32_t tileX, uint32_t tileY) {
            const auto& res = GetFramework()->GetResolutionInfo();
            auto desc = TextureDesc::Tex2D(name, format, DivideRoundingUp(res.RenderWidth, tileX),
                DivideRoundingUp(res.RenderHeight, tileY), 1, 1, ResourceFlags::AllowUnorderedAccess);
            const auto resize = tileX == 8 ? +[](TextureDesc& resized, uint32_t, uint32_t, uint32_t w, uint32_t h) {
                resized.Width = DivideRoundingUp(w, 8u);
                resized.Height = DivideRoundingUp(h, 4u);
            } : +[](TextureDesc& resized, uint32_t, uint32_t, uint32_t w, uint32_t h) {
                resized.Width = w;
                resized.Height = h;
            };
            return GetDynamicResourcePool()->CreateTexture(&desc,
                ResourceState::NonPixelShaderResource | ResourceState::PixelShaderResource, resize);
        };
        if (!custom || classify)
            hitMask = makeTexture(L"FidelityFX tile hit mask", ResourceFormat::R32_UINT, 8, 4);
        if (classifyInline)
            activeMask = makeTexture(L"FidelityFX active shadow pixels", ResourceFormat::R32_UINT, 8, 4);
        if (useDenoiser)
        {
            output = makeTexture(L"FidelityFX denoised shadows", ResourceFormat::RGBA8_UNORM, 1, 1);
            motion = GetFramework()->GetRenderTexture(L"GBufferMotionVectorRT");
            CauldronAssert(ASSERT_CRITICAL, motion != nullptr, L"Missing G-buffer motion vectors for shadow denoising");
        }
        if (custom)
        {
            visibility = makeTexture(L"Multisample shadow visibility",
                compact ? ResourceFormat::R16_FLOAT : ResourceFormat::R32_FLOAT, 1, 1);
            if (custom == 4)
            {
                history[0] = makeTexture(L"Shadow history 0", ResourceFormat::R32_UINT, 1, 1);
                history[1] = makeTexture(L"Shadow history 1", ResourceFormat::R32_UINT, 1, 1);
                output = history[0];
                motion = GetFramework()->GetRenderTexture(L"GBufferMotionVectorRT");
                CauldronAssert(ASSERT_CRITICAL, motion != nullptr, L"Missing motion vectors for temporal shadow reconstruction");
            }
            else
                output = custom == 1 ? visibility
                    : makeTexture(L"Reconstructed shadow visibility", ResourceFormat::R32_FLOAT, 1, 1);
        }
        if (useClassifier)
        {
            BufferDesc desc{};
            desc.Type = BufferType::Data;
            desc.Flags = ResourceFlags::AllowUnorderedAccess;
            desc.Name = L"FidelityFX shadow classifier tile count";
            desc.Stride = sizeof(uint32_t);
            desc.Size = 3 * sizeof(uint32_t);
            tileCount = GetDynamicResourcePool()->CreateBuffer(&desc, ResourceState::CopyDest);
            desc.Name = L"FidelityFX shadow classifier indirect arguments";
            desc.Flags = ResourceFlags::AllowUnorderedAccess | ResourceFlags::AllowIndirect;
            dispatchArgs = GetDynamicResourcePool()->CreateBuffer(&desc, ResourceState::IndirectArgument);
            desc.Flags = ResourceFlags::AllowUnorderedAccess;
            desc.Name = L"FidelityFX shadow classifier tile list";
            desc.Stride = 4 * sizeof(uint32_t);
            const auto resize = +[](BufferDesc& resized, uint32_t, uint32_t, uint32_t w, uint32_t h) {
                resized.Size = DivideRoundingUp(w, 8u) * DivideRoundingUp(h, 4u) * resized.Stride;
            };
            const auto& res = GetFramework()->GetResolutionInfo();
            resize(desc, 0, 0, res.RenderWidth, res.RenderHeight);
            tiles = GetDynamicResourcePool()->CreateBuffer(&desc, ResourceState::NonPixelShaderResource, resize);
        }
    }

    static legacy_vk::Image ImageResource(const Texture* texture)
    {
        auto* resource = texture->GetResource()->GetImpl();
        return {resource->GetImage(), resource->GetImageCreateInfo()};
    }

    void Classify(CommandList* commands, const Texture* normals, const Texture* sceneDepth)
    {
        GPUScopedProfileCapture marker(commands, L"FidelityFX Shadow Classifier dispatch");
        const LightComponent* sun = nullptr;
        for (const auto* component : LightComponentMgr::Get()->GetComponentList())
        {
            const auto* light = static_cast<const LightComponent*>(component);
            if (component->GetOwner()->IsActive() && light->GetType() == LightType::Directional)
            {
                sun = light;
                break;
            }
        }
        CauldronAssert(ASSERT_CRITICAL, sun && sun->GetCascadesCount() > 0 && sun->GetCascadesCount() <= 4,
            L"FidelityFX classifier requires 1–4 cascades on the first directional light");
        const auto buffer = [](const Buffer* entry) -> legacy_vk::Buffer {
            auto* resource = entry->GetResource()->GetImpl();
            return {resource->GetBuffer(), resource->GetBufferCreateInfo(), entry->GetDesc().Stride};
        };
        legacy_vk::ClassifierFrame data{};
        data.commandBuffer = commands->GetImpl()->VKCmdBuffer();
        data.depth = ImageResource(sceneDepth);
        data.normals = ImageResource(normals);
        data.hitMask = ImageResource(hitMask);
        data.tiles = buffer(tiles);
        data.tileCount = buffer(tileCount);
        data.cascadeCount = static_cast<uint32_t>(sun->GetCascadesCount());
        const auto direction = -sun->GetDirection();
        memcpy(data.lightDirection, math::toFloatPtr(direction), sizeof(data.lightDirection));
        memcpy(data.lightView, &sun->GetView(), sizeof(data.lightView));
        memcpy(data.inverseLightView, &sun->GetInverseView(), sizeof(data.inverseLightView));
        memcpy(data.viewToWorld, &GetScene()->GetCurrentCamera()->GetInverseViewProjection(), sizeof(data.viewToWorld));
        auto* maps = GetFramework()->GetShadowMapResourcePool();
        for (uint32_t i = 0; i < data.cascadeCount; ++i)
        {
            data.cascades[i] = ImageResource(maps->GetRenderTarget(sun->GetShadowMapIndex(i)));
            // The matrix maps to atlas UV coordinates. The classifier uses texelFetch.
            const auto extent = data.cascades[i].createInfo.extent;
            CauldronAssert(ASSERT_CRITICAL, extent.width == extent.height &&
                (i == 0 || extent.width == data.cascades[0].createInfo.extent.width),
                L"FidelityFX shadow cascades require equal square shadow atlas extents");
            data.cascadeSize = static_cast<float>(extent.width);
            const Vec4 uv = maps->GetTransformation(sun->GetShadowMapRect(i));
            const Mat4 transform = Mat4::translation(Vec3(uv.getZ(), uv.getW(), 0.f)) *
                                   Mat4::scale(Vec3(uv.getX(), uv.getY(), 1.f)) * sun->GetShadowProjection(i);
            const Vec4 scale(transform.getCol0().getX(), transform.getCol1().getY(), transform.getCol2().getZ(), 1.f);
            const Vec4 offset(transform.getCol3().getX(), transform.getCol3().getY(), transform.getCol3().getZ(), 0.f);
            memcpy(data.cascadeScale[i], math::toFloatPtr(scale), sizeof(scale));
            memcpy(data.cascadeOffset[i], math::toFloatPtr(offset), sizeof(offset));
        }
        const uint32_t offsets[] = {0, 4, 8};
        const uint32_t values[] = {0, 1, 1};
        WriteBufferImmediate(commands, tileCount->GetResource(), 3, offsets, values);
        auto toWrite = ResourceState::UnorderedAccess;
        auto toRead = ResourceState::NonPixelShaderResource;
        Barrier begin[] = {Barrier::Transition(tiles->GetResource(), toRead, toWrite),
                           Barrier::Transition(tileCount->GetResource(), ResourceState::CopyDest, toWrite)};
        ResourceBarrier(commands, 2, begin);
        const auto error = dispatchClassifier(classifier, data);
        CauldronAssert(ASSERT_CRITICAL, error == 0, L"FidelityFX shadow classifier dispatch failed (0x%x)", error);
        Barrier finish[] = {Barrier::Transition(tiles->GetResource(), toWrite, toRead),
                            Barrier::Transition(tileCount->GetResource(), toWrite, toRead),
                            Barrier::UAV(hitMask->GetResource())};
        ResourceBarrier(commands, 3, finish);
    }

    void Reconstruct(CommandList* commands, ParameterSet* parameters, uint32_t w, uint32_t h)
    {
        const auto dispatchPass = [&](const wchar_t* name, PipelineObject* pipeline, const Texture* target) {
            GPUScopedProfileCapture marker(commands, name);
            const auto read = ResourceState::NonPixelShaderResource | ResourceState::PixelShaderResource;
            const auto write = ResourceState::UnorderedAccess;
            auto begin = Barrier::Transition(target->GetResource(), read, write);
            ResourceBarrier(commands, 1, &begin);
            parameters->Bind(commands, pipeline);
            SetPipelineState(commands, pipeline);
            Dispatch(commands, DivideRoundingUp(w, 8u), DivideRoundingUp(h, 8u), 1);
            auto ready = Barrier::Transition(target->GetResource(), write, read);
            ResourceBarrier(commands, 1, &ready);
        };
        dispatchPass(L"Multisample shadow ray queries", traceVisibility, visibility);
        if (reconstruct)
            dispatchPass(L"Custom shadow reconstruction", reconstruct, output);
    }

    bool PrepareHistory(ParameterSet* parameters, uint32_t w, uint32_t h, uint32_t simulationFrame)
    {
        if (!history[0])
            return false;
        const bool valid = historyWidth == w && historyHeight == h &&
            (historyResetFrame == 0 || simulationFrame != historyResetFrame);
        if (historyResetFrame && simulationFrame == historyResetFrame)
            CAUDRON_LOG_INFO(L"Shadow temporal history reset at simulation frame %u", simulationFrame);
        historyWidth = w;
        historyHeight = h;
        output = history[historyIndex];
        historyIndex ^= 1u;
        parameters->SetTextureSRV(history[historyIndex], ViewDimension::Texture2D, 15 + MAX_SHADOW_MAP_TEXTURES_COUNT);
        parameters->SetTextureSRV(output, ViewDimension::Texture2D, 8 + MAX_SHADOW_MAP_TEXTURES_COUNT);
        parameters->SetTextureUAV(output, ViewDimension::Texture2D, 6);
        return valid;
    }

    void Execute(CommandList* commands, ParameterSet* parameters, const Texture* normals, const Texture* sceneDepth, uint32_t w, uint32_t h)
    {
        if (traceVisibility && !useClassifier)
        {
            Reconstruct(commands, parameters, w, h);
            return;
        }
        if (width != w || height != h)
        {
            if (context || classifier)
            {
                GetDevice()->FlushAllCommandQueues();
                if (context) destroy(context);
                if (classifier) destroyClassifier(classifier);
            }
            auto* device = GetDevice()->GetImpl();
            if (useDenoiser)
            {
                const auto error = create(device->VKDevice(), device->VKPhysicalDevice(), w, h, GetConfig()->InvertedDepth, &context);
                CauldronAssert(ASSERT_CRITICAL, error == 0, L"FidelityFX shadow denoiser context failed (0x%x)", error);
            }
            if (useClassifier)
            {
                const auto error = createClassifier(device->VKDevice(), device->VKPhysicalDevice(), w, h, GetConfig()->InvertedDepth, &classifier);
                CauldronAssert(ASSERT_CRITICAL, error == 0, L"FidelityFX shadow classifier context failed (0x%x)", error);
            }
            width = w;
            height = h;
            frame = 0;
        }

        const auto read = ResourceState::NonPixelShaderResource | ResourceState::PixelShaderResource;
        constexpr auto write = ResourceState::UnorderedAccess;
        auto hitWrite = Barrier::Transition(hitMask->GetResource(), read, write);
        ResourceBarrier(commands, 1, &hitWrite);
        if (useDenoiser)
        {
            auto outputWrite = Barrier::Transition(output->GetResource(), read, write);
            ResourceBarrier(commands, 1, &outputWrite);
        }
        if (useClassifier)
        {
            Classify(commands, normals, sceneDepth);
            GPUScopedProfileCapture marker(commands, L"FidelityFX classifier indirect arguments");
            auto argsWrite = Barrier::Transition(dispatchArgs->GetResource(), ResourceState::IndirectArgument, write);
            ResourceBarrier(commands, 1, &argsWrite);
            parameters->Bind(commands, buildDispatch);
            SetPipelineState(commands, buildDispatch);
            Dispatch(commands, 1, 1, 1);
            auto argsRead = Barrier::Transition(dispatchArgs->GetResource(), write, ResourceState::IndirectArgument);
            ResourceBarrier(commands, 1, &argsRead);
        }
        {
            GPUScopedProfileCapture marker(commands, activeMask ? L"FidelityFX classifier tile scatter" : L"FidelityFX shadow mask ray queries");
            if (activeMask)
            {
                auto clearState = Barrier::Transition(activeMask->GetResource(), read, ResourceState::CopyDest);
                ResourceBarrier(commands, 1, &clearState);
                const VkClearColorValue zero{};
                const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage(commands->GetImpl()->VKCmdBuffer(), activeMask->GetResource()->GetImpl()->GetImage(),
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
                auto scatterState = Barrier::Transition(activeMask->GetResource(), ResourceState::CopyDest, write);
                ResourceBarrier(commands, 1, &scatterState);
            }
            parameters->Bind(commands, trace);
            SetPipelineState(commands, trace);
            if (useClassifier)
                vkCmdDispatchIndirect(commands->GetImpl()->VKCmdBuffer(), dispatchArgs->GetResource()->GetImpl()->GetBuffer(), 0);
            else
                Dispatch(commands, DivideRoundingUp(w, 8u), DivideRoundingUp(h, 4u), 1);
            if (activeMask)
            {
                auto activeRead = Barrier::Transition(activeMask->GetResource(), write, read);
                ResourceBarrier(commands, 1, &activeRead);
            }
        }
        auto hitRead = Barrier::Transition(hitMask->GetResource(), write, read);
        ResourceBarrier(commands, 1, &hitRead);
        if (useClassifier)
        {
            auto reset = Barrier::Transition(tileCount->GetResource(), ResourceState::NonPixelShaderResource, ResourceState::CopyDest);
            ResourceBarrier(commands, 1, &reset);
        }
        if (!useDenoiser)
        {
            if (traceVisibility)
                Reconstruct(commands, parameters, w, h);
            return;
        }
        legacy_vk::ShadowFrame data{commands->GetImpl()->VKCmdBuffer(), ImageResource(hitMask), ImageResource(sceneDepth),
                                   ImageResource(motion), ImageResource(normals), ImageResource(output)};
        auto* camera = GetScene()->GetCurrentCamera();
        const auto& inverseViewProjection = camera->GetInverseViewProjection();
        const auto reprojection = camera->GetPreviousViewProjection() * inverseViewProjection;
        const auto eye = camera->GetCameraPos();
        memcpy(data.eye, math::toFloatPtr(eye), sizeof(data.eye));
        memcpy(data.projectionInverse, &camera->GetInverseProjection(), sizeof(data.projectionInverse));
        memcpy(data.reprojection, &reprojection, sizeof(data.reprojection));
        memcpy(data.viewProjectionInverse, &inverseViewProjection, sizeof(data.viewProjectionInverse));
        data.frame = frame++;
        {
            GPUScopedProfileCapture marker(commands, L"FidelityFX Shadow Denoiser dispatch");
            struct Timings
            {
                CommandList* commands;
                ProfileCapture capture{};
            } timings{commands};
            const auto callback = +[](void* payload, const char* label) {
                auto& timing = *static_cast<Timings*>(payload);
                if (label)
                {
                    wchar_t wide[64]{};
                    MultiByteToWideChar(CP_UTF8, 0, label, -1, wide, static_cast<int>(std::size(wide)));
                    timing.capture = GetProfiler()->BeginGPU(timing.commands, wide);
                }
                else
                {
                    GetProfiler()->EndGPU(timing.commands, timing.capture);
                }
            };
            const auto error = dispatchProfiled && GetConfig()->EnableBenchmark
                ? dispatchProfiled(context, data, callback, &timings) : dispatch(context, data);
            CauldronAssert(ASSERT_CRITICAL, error == 0, L"FidelityFX shadow denoiser dispatch failed (0x%x)", error);
        }
        auto ready = Barrier::Transition(output->GetResource(), write, read);
        ResourceBarrier(commands, 1, &ready);
    }
};
#endif

void LightingRenderModule::Init([[maybe_unused]] const json& initData)
{
#if defined(_VK)
    m_RayTracedShadows = initData.is_object() && initData.value("RayTracedShadows", false) &&
                        GetConfig()->BuildRayTracingAccelerationStructure && GetDevice()->FeatureSupported(DeviceFeature::RT_1_1);
    const bool denoise = m_RayTracedShadows && initData.value("FidelityFXShadowDenoiser", false);
    const int custom = m_RayTracedShadows && !denoise
        ? std::clamp(initData.value("FidelityFXCustomShadowDenoiser", 0), 0, 4) : 0;
    const bool compact = custom == 3 && initData.value("FidelityFXShadowCompactVisibility", false);
    if (compact)
    {
        VkFormatProperties3 storage{VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
        VkFormatProperties2 format{VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, &storage};
        vkGetPhysicalDeviceFormatProperties2(GetDevice()->GetImpl()->VKPhysicalDevice(), VK_FORMAT_R16_SFLOAT, &format);
        const auto required = VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT |
            VK_FORMAT_FEATURE_2_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT;
        CauldronAssert(ASSERT_CRITICAL, (storage.optimalTilingFeatures & required) == required,
            L"R16 shadow visibility requires sampled and formatless storage image support");
    }
    const bool classify = m_RayTracedShadows && initData.value("FidelityFXShadowClassifier", false);
    const bool classifyInline = classify && !denoise && initData.value("FidelityFXShadowClassifierInline", false);
    const bool rawMask = m_RayTracedShadows && initData.value("FidelityFXRawShadowMask", false);
    if (m_RayTracedShadows && GetConfig()->EnableBenchmark)
    {
        const auto surveyFrame = initData.value("FidelityFXShadowSurveyFrame", 0u);
        if (surveyFrame)
            m_pShadowSurvey = new VkShadowSurvey(surveyFrame);
    }
    if (denoise || classify || rawMask || custom)
    {
        m_pShadowDenoiser = new VkShadowDenoiser;
        m_pShadowDenoiser->Init(denoise, classify, classifyInline, custom, compact);
        if (GetConfig()->EnableBenchmark)
            m_pShadowDenoiser->historyResetFrame = initData.value("FidelityFXShadowHistoryResetFrame", 0u);
    }
#endif
    // Init resources
    m_pDiffuseTexture = GetFramework()->GetRenderTexture(L"GBufferAlbedoRT");
    m_pNormalTexture = GetFramework()->GetRenderTexture(L"GBufferNormalRT");
    m_pAoRoughnessMetallicTexture = GetFramework()->GetRenderTexture(L"GBufferAoRoughnessMetallicRT");
    m_pDepthTexture = GetFramework()->GetRenderTexture(L"GBufferDepth");
#if defined(_VK)
    const auto reflectionMode = initData.value("FidelityFXReflectionMode", std::string("legacy"));
    const bool reflectionAdaptiveScreen = reflectionMode == "adaptive-screen";
    const bool reflectionFused = reflectionAdaptiveScreen || reflectionMode == "fused" || reflectionMode == "selective" ||
        reflectionMode == "short-march" || reflectionMode == "filtered-fused";
    const bool reflectionTiles2D = reflectionMode == "filtered-2d" || reflectionMode == "filtered-guarded" ||
        reflectionMode == "filtered-fused";
    const bool reflectionFiltered = reflectionMode == "filtered" || reflectionTiles2D;
    const bool reflectionHybrid = reflectionMode == "hybrid" || reflectionMode == "queued" ||
        reflectionMode == "guarded" || reflectionFiltered || reflectionFused;
    const bool reflectionQueued = reflectionMode == "queued-direct" || reflectionMode == "queued" ||
        reflectionMode == "guarded" || reflectionFiltered || reflectionFused;
    const auto reflectionSamples = std::clamp(initData.value("FidelityFXReflectionSamples", 1), 1, 32);
    if (m_RayTracedShadows && initData.value("ReflectionRange", 160) > 0 && reflectionMode != "legacy")
        m_pReflectionMaterials = new VkReflectionMaterials;
    if (m_pReflectionMaterials && reflectionQueued)
    {
        m_pReflectionQueues = new VkReflectionQueues(reflectionHybrid, reflectionFused, reflectionAdaptiveScreen, reflectionSamples,
            GetConfig()->EnableBenchmark ? initData.value("FidelityFXReflectionSurveyFrame", 0u) : 0u);
        if (reflectionFiltered)
            m_pReflectionQueues->filter = std::make_unique<VkReflectionFilter>(
                StringToWString(initData.value("FidelityFXReflectionDenoiserBridge", std::string{})),
                m_pNormalTexture, reflectionTiles2D);
    }
    if (m_RayTracedShadows && !reflectionAdaptiveScreen &&
        (initData.value("FidelityFXHybridReflections", false) || reflectionHybrid))
        m_pReflectionHierarchy = new VkReflectionHierarchy(m_pDepthTexture);
#endif

    // Root Signature
    RootSignatureDesc signatureDesc;
    signatureDesc.AddConstantBufferView(0, ShaderBindStage::Compute, 1); // scene information
    signatureDesc.AddConstantBufferView(1, ShaderBindStage::Compute, 1);  // scene lighting information
    signatureDesc.AddConstantBufferView(2, ShaderBindStage::Compute, 1); // IBL factor
    signatureDesc.AddTextureSRVSet(0, ShaderBindStage::Compute, 1); // diffuse
    signatureDesc.AddTextureSRVSet(1, ShaderBindStage::Compute, 1); // normal
    signatureDesc.AddTextureSRVSet(2, ShaderBindStage::Compute, 1); // specular roughness
    signatureDesc.AddTextureSRVSet(3, ShaderBindStage::Compute, 1); // depth
    signatureDesc.AddTextureSRVSet(4, ShaderBindStage::Compute, 1); // brdfTexture
    signatureDesc.AddTextureSRVSet(5, ShaderBindStage::Compute, 1); // irradianceCube
    signatureDesc.AddTextureSRVSet(6, ShaderBindStage::Compute, 1); // prefilteredCube
    signatureDesc.AddTextureSRVSet(7, ShaderBindStage::Compute, MAX_SHADOW_MAP_TEXTURES_COUNT); // shadow maps
    if (m_RayTracedShadows)
        signatureDesc.AddRTAccelerationStructureSet(7 + MAX_SHADOW_MAP_TEXTURES_COUNT, ShaderBindStage::Compute, 1);
    signatureDesc.AddTextureUAVSet(0, ShaderBindStage::Compute, 1);  // ColorTarget output
#if defined(_VK)
    if (m_pShadowSurvey)
        signatureDesc.AddBufferUAVSet(4, ShaderBindStage::Compute, 1);
    if (m_pReflectionHierarchy)
        signatureDesc.AddTextureSRVSet(11 + MAX_SHADOW_MAP_TEXTURES_COUNT, ShaderBindStage::Compute, 1);
    if (m_pReflectionMaterials)
    {
        signatureDesc.AddBufferSRVSet(VkReflectionMaterials::meshSlot, ShaderBindStage::Compute, 1);
        signatureDesc.AddBufferSRVSet(VkReflectionMaterials::surfaceSlot, ShaderBindStage::Compute, 1);
        signatureDesc.AddTextureSRVSet(VkReflectionMaterials::textureSlot, ShaderBindStage::Compute, VkReflectionMaterials::textureCapacity);
        SamplerDesc materialSampler;
        materialSampler.Filter = FilterFunc::MinMagMipLinear;
        materialSampler.AddressU = AddressMode::Wrap;
        materialSampler.AddressV = AddressMode::Wrap;
        signatureDesc.AddStaticSamplers(5, ShaderBindStage::Compute, 1, &materialSampler);
    }
    if (m_pReflectionQueues)
        m_pReflectionQueues->AddBindings(signatureDesc);
    if (m_pShadowDenoiser)
    {
        signatureDesc.AddTextureSRVSet(8 + MAX_SHADOW_MAP_TEXTURES_COUNT, ShaderBindStage::Compute, 1);
        if (m_pShadowDenoiser->hitMask)
            signatureDesc.AddTextureUAVSet(1, ShaderBindStage::Compute, 1);
        if (classify)
        {
            signatureDesc.AddBufferUAVSet(2, ShaderBindStage::Compute, 1);
            signatureDesc.AddBufferSRVSet(9 + MAX_SHADOW_MAP_TEXTURES_COUNT, ShaderBindStage::Compute, 1);
            signatureDesc.AddBufferSRVSet(10 + MAX_SHADOW_MAP_TEXTURES_COUNT, ShaderBindStage::Compute, 1);
        }
        if (classifyInline)
        {
            signatureDesc.AddTextureSRVSet(12 + MAX_SHADOW_MAP_TEXTURES_COUNT, ShaderBindStage::Compute, 1);
            signatureDesc.AddTextureUAVSet(3, ShaderBindStage::Compute, 1);
        }
        if (custom)
        {
            signatureDesc.AddTextureUAVSet(5, ShaderBindStage::Compute, 1);
            if (classifyInline)
                signatureDesc.AddTextureSRVSet(13 + MAX_SHADOW_MAP_TEXTURES_COUNT, ShaderBindStage::Compute, 1);
            if (custom > 1)
            {
                signatureDesc.AddTextureSRVSet(14 + MAX_SHADOW_MAP_TEXTURES_COUNT, ShaderBindStage::Compute, 1);
                signatureDesc.AddTextureUAVSet(6, ShaderBindStage::Compute, 1);
            }
            if (custom == 4)
            {
                signatureDesc.AddTextureSRVSet(15 + MAX_SHADOW_MAP_TEXTURES_COUNT, ShaderBindStage::Compute, 1);
                signatureDesc.AddTextureSRVSet(16 + MAX_SHADOW_MAP_TEXTURES_COUNT, ShaderBindStage::Compute, 1);
            }
        }
    }
#endif

    SamplerDesc pointSampler; // default is enough
    pointSampler.Filter = FilterFunc::MinMagMipPoint;
    std::vector<SamplerDesc> samplers;
    samplers.push_back(pointSampler);
    signatureDesc.AddStaticSamplers(0, ShaderBindStage::Compute, static_cast<uint32_t>(samplers.size()), samplers.data());

    static bool s_InvertedDepth = GetConfig()->InvertedDepth;

    SamplerDesc comparisonSampler;
    comparisonSampler.Comparison = s_InvertedDepth ? ComparisonFunc::GreaterEqual : ComparisonFunc::LessEqual;
    comparisonSampler.Filter = FilterFunc::ComparisonMinMagLinearMipPoint;
    comparisonSampler.MaxAnisotropy = 1;
    samplers.clear();
    samplers.push_back(comparisonSampler);
    signatureDesc.AddStaticSamplers(1, ShaderBindStage::Compute, static_cast<uint32_t>(samplers.size()), samplers.data());

    // Setup samplers for brdfTexture, irradianceCube and prefilteredCube
    {
        SamplerDesc prefilteredCubeSampler;
        prefilteredCubeSampler.AddressW = AddressMode::Wrap;
        prefilteredCubeSampler.Filter = FilterFunc::MinMagMipLinear;
        prefilteredCubeSampler.MaxAnisotropy = 1;

        samplers.clear();
        samplers.push_back(prefilteredCubeSampler);
        signatureDesc.AddStaticSamplers(2, ShaderBindStage::Compute, static_cast<uint32_t>(samplers.size()), samplers.data());
        signatureDesc.AddStaticSamplers(4, ShaderBindStage::Compute, static_cast<uint32_t>(samplers.size()), samplers.data());


        SamplerDesc irradianceCubeSampler;
        irradianceCubeSampler.Filter = FilterFunc::MinMagMipPoint;
        irradianceCubeSampler.AddressW = AddressMode::Wrap;
        irradianceCubeSampler.MaxAnisotropy = 1;
        samplers.clear();
        samplers.push_back(irradianceCubeSampler);
        signatureDesc.AddStaticSamplers(3, ShaderBindStage::Compute, static_cast<uint32_t>(samplers.size()), samplers.data());
    }

    m_pRootSignature = RootSignature::CreateRootSignature(L"LightingRenderModule_RootSignature", signatureDesc);

    m_pRenderTarget = GetFramework()->GetColorTargetForCallback(GetName());
    CauldronAssert(ASSERT_CRITICAL, m_pRenderTarget != nullptr, L"Couldn't find or create the render target of PBRLightingRenderModule.");

    m_pRenderTargetRasterView = GetFramework()->GetRasterViewAllocator()->RequestRasterView(m_pRenderTarget, ViewDimension::Texture2D);

    // Setup the pipeline object
    PipelineDesc psoDesc;
    psoDesc.SetRootSignature(m_pRootSignature);

    DefineList defineList;
#if defined(_VK)
    const auto makeShadowDefines = [&defineList] {
        auto shadowDefines = defineList;
        shadowDefines.erase(L"RT_REFLECTION_WORLD");
        shadowDefines.erase(L"RT_REFLECTION_QUEUES");
        shadowDefines.erase(L"RT_HYBRID_REFLECTIONS");
        return shadowDefines;
    };
#endif
    defineList.emplace(L"NUM_THREAD_X", std::to_wstring(g_NumThreadX));
    defineList.emplace(L"NUM_THREAD_Y", std::to_wstring(g_NumThreadY));
    defineList.emplace(L"DEF_SSAO", std::to_wstring(1));
    if (m_RayTracedShadows)
    {
        defineList.emplace(L"RT_LIGHTING", L"1");
        const int shadowRays = std::clamp(initData.value("ShadowRays", 1), custom ? 1 : 0, custom == 3 ? 40 : 48);
        defineList.emplace(L"RT_SHADOW_RAYS", std::to_wstring(shadowRays));
        defineList.emplace(L"RT_SHADOW_SECONDARY_RAYS", std::to_wstring(std::clamp(
            initData.value("SecondaryShadowRays", shadowRays), 0, 48)));
        defineList.emplace(L"RT_REFLECTION_RANGE", std::to_wstring(std::clamp(initData.value("ReflectionRange", 160), 0, 512)));
        defineList.emplace(L"RT_TLAS_REGISTER", L"t" + std::to_wstring(7 + MAX_SHADOW_MAP_TEXTURES_COUNT));
#if defined(_VK)
        psoDesc.GetImpl()->m_AllowMdlas = true;
        const auto& layout = GetConfig()->RayTracingLayout;
        if ((layout == "native" || layout == "adaptive" || layout == "switch") &&
            GetDevice()->GetImpl()->SupportsMdlas())
            defineList.emplace(L"RT_COMPLETE_TRIANGLE_RAY_QUERY", L"1");
        if (m_pReflectionMaterials)
        {
            defineList.emplace(L"RT_REFLECTION_WORLD", L"1");
            defineList.emplace(L"RT_REFLECTION_SAMPLES", std::to_wstring(reflectionSamples));
            defineList.emplace(L"RT_REFLECTION_MESH_SLOT", L"t" + std::to_wstring(VkReflectionMaterials::meshSlot));
            defineList.emplace(L"RT_REFLECTION_SURFACE_SLOT", L"t" + std::to_wstring(VkReflectionMaterials::surfaceSlot));
            defineList.emplace(L"RT_REFLECTION_TEXTURE_SLOT", L"t" + std::to_wstring(VkReflectionMaterials::textureSlot));
        }
        if (m_pReflectionQueues)
        {
            defineList.emplace(L"RT_REFLECTION_QUEUES", L"1");
            defineList.emplace(L"RT_REFLECTION_RESULT_SLOT", L"t" + std::to_wstring(VkReflectionQueues::resultSlot));
            if (m_pReflectionQueues->surveyFrame) defineList.emplace(L"RT_REFLECTION_SURVEY", L"1");
            if (reflectionMode == "guarded" || reflectionMode == "filtered-guarded" ||
                reflectionMode == "filtered-fused" || reflectionMode == "selective")
                defineList.emplace(L"RT_REFLECTION_STRICT", L"1");
            if (reflectionMode == "selective") defineList.emplace(L"RT_REFLECTION_SELECTIVE", L"1");
            if (reflectionMode == "short-march")
            {
                defineList.emplace(L"RT_REFLECTION_STRICT", L"1");
                defineList.emplace(L"RT_REFLECTION_MARCH_LIMIT", L"12");
            }
            if (reflectionAdaptiveScreen)
            {
                defineList.emplace(L"RT_REFLECTION_STRICT", L"1");
                defineList.emplace(L"RT_REFLECTION_ADAPTIVE_SCREEN", L"1");
            }
            if (m_pReflectionQueues->filter)
            {
                defineList.emplace(L"RT_REFLECTION_DENOISE", L"1");
                defineList.emplace(L"RT_REFLECTION_TILE_HEADER", m_pReflectionQueues->filter->tiles2D ? L"1" : L"0");
            }
            if (reflectionFused) defineList.emplace(L"RT_REFLECTION_FUSED", L"1");
            if (initData.value("FidelityFXReflectionAnimateSamples", false))
                defineList.emplace(L"RT_REFLECTION_ANIMATED_SAMPLES", L"1");
        }
        if (m_pShadowSurvey)
            defineList.emplace(L"RT_SHADOW_SURVEY", L"1");
        if (m_pReflectionHierarchy || (m_pReflectionQueues && reflectionAdaptiveScreen))
        {
            defineList.emplace(L"RT_HYBRID_REFLECTIONS", L"1");
            defineList.emplace(L"RT_HIERARCHY_REGISTER", L"t" + std::to_wstring(11 + MAX_SHADOW_MAP_TEXTURES_COUNT));
            defineList.emplace(L"RT_INVERTED_DEPTH", GetConfig()->InvertedDepth ? L"1" : L"0");
        }
        if (m_pShadowDenoiser)
        {
            defineList.emplace(L"RT_SHADOW_MASK", L"1");
            if (initData.value("FidelityFXShadowCenterRay", false))
                defineList.emplace(L"RT_SHADOW_CENTER_RAY", L"1");
            if (denoise || custom)
                defineList.emplace(L"RT_SHADOW_DENOISER", L"1");
            if (classify)
            {
                defineList.emplace(L"RT_SHADOW_CLASSIFIER", L"1");
                defineList.emplace(L"RT_TILE_LIST", L"t" + std::to_wstring(9 + MAX_SHADOW_MAP_TEXTURES_COUNT));
                defineList.emplace(L"RT_TILE_COUNT", L"t" + std::to_wstring(10 + MAX_SHADOW_MAP_TEXTURES_COUNT));
            }
            if (classifyInline)
            {
                defineList.emplace(L"RT_CLASSIFIER_INLINE", L"1");
                defineList.emplace(L"RT_CLASSIFIER_GUARD",
                    std::to_wstring(std::clamp(initData.value("FidelityFXShadowClassifierGuard", 0), 0, 2)));
                defineList.emplace(L"RT_ACTIVE_MASK", L"t" + std::to_wstring(12 + MAX_SHADOW_MAP_TEXTURES_COUNT));
            }
            defineList.emplace(L"RT_DENOISED_REGISTER", L"t" + std::to_wstring(8 + MAX_SHADOW_MAP_TEXTURES_COUNT));
            const auto buildShadowPipeline = [&](const wchar_t* entry, const wchar_t* label) {
                PipelineDesc shadowDesc;
                shadowDesc.SetRootSignature(m_pRootSignature);
                shadowDesc.GetImpl()->m_AllowMdlas = true;
                auto shadowDefines = makeShadowDefines();
                auto shader = ShaderBuildDesc::Compute(L"lighting.hlsl", entry, ShaderModel::SM6_5, &shadowDefines);
                shadowDesc.AddShaderDesc(shader);
                return PipelineObject::CreatePipelineObject(label, shadowDesc);
            };
            if (custom)
            {
                defineList.emplace(L"RT_SHADOW_CUSTOM", std::to_wstring(custom));
                if (compact)
                    defineList.emplace(L"RT_SHADOW_COMPACT", L"1");
                if (custom == 3)
                {
                    defineList.emplace(L"RT_SHADOW_REFINE_RADIUS", std::to_wstring(
                        std::clamp(initData.value("FidelityFXShadowRefineRadius", 1), 1, 3)));
                    if (classifyInline && initData.value("FidelityFXShadowRecheckClassified", false))
                        defineList.emplace(L"RT_SHADOW_RECHECK_CLASSIFIED", L"1");
                }
                defineList.emplace(L"RT_CLASSIFIED_HIT_REGISTER", L"t" + std::to_wstring(13 + MAX_SHADOW_MAP_TEXTURES_COUNT));
                defineList.emplace(L"RT_SHADOW_VISIBILITY_REGISTER", L"t" + std::to_wstring(14 + MAX_SHADOW_MAP_TEXTURES_COUNT));
                if (custom == 4)
                {
                    defineList.emplace(L"RT_SHADOW_HISTORY_REGISTER", L"t" + std::to_wstring(15 + MAX_SHADOW_MAP_TEXTURES_COUNT));
                    defineList.emplace(L"RT_SHADOW_MOTION_REGISTER", L"t" + std::to_wstring(16 + MAX_SHADOW_MAP_TEXTURES_COUNT));
                }
                m_pShadowDenoiser->traceVisibility = buildShadowPipeline(L"TraceShadowVisibilityCS", L"Trace multisample visibility");
                if (custom > 1)
                    m_pShadowDenoiser->reconstruct = buildShadowPipeline(L"ReconstructShadowVisibilityCS", L"Reconstruct multisample visibility");
            }
            if (!custom || classify)
                m_pShadowDenoiser->trace = buildShadowPipeline(classifyInline ? L"ScatterShadowTilesCS" : L"TraceShadowMaskCS", L"FidelityFX shadow mask trace");
            if (classify)
            {
                PipelineDesc dispatchDesc;
                dispatchDesc.SetRootSignature(m_pRootSignature);
                auto shadowDefines = makeShadowDefines();
                auto dispatchShader = ShaderBuildDesc::Compute(L"lighting.hlsl", L"BuildShadowDispatchCS", ShaderModel::SM6_5, &shadowDefines);
                dispatchDesc.AddShaderDesc(dispatchShader);
                m_pShadowDenoiser->buildDispatch = PipelineObject::CreatePipelineObject(L"FidelityFX prepare shadow dispatch", dispatchDesc);
            }
        }
#endif
    }

    // Setup the shaders to build on the pipeline object
#if defined(_VK)
    if (m_pShadowSurvey)
    {
        PipelineDesc surveyDesc;
        surveyDesc.SetRootSignature(m_pRootSignature);
        auto shadowDefines = makeShadowDefines();
        auto surveyShader = ShaderBuildDesc::Compute(L"lighting.hlsl", L"CountShadowRaysCS", ShaderModel::SM6_5, &shadowDefines);
        surveyDesc.AddShaderDesc(surveyShader);
        m_pShadowSurvey->pipeline = PipelineObject::CreatePipelineObject(L"FidelityFX shadow ray survey", surveyDesc);
    }
#endif
    std::wstring shaderPath = L"lighting.hlsl";
    ShaderBuildDesc computeDesc = ShaderBuildDesc::Compute(shaderPath.c_str(), L"MainCS",
        m_RayTracedShadows ? ShaderModel::SM6_5 : ShaderModel::SM6_0, &defineList);
    psoDesc.AddShaderDesc(computeDesc);

#if defined(_VK)
    std::vector<const wchar_t*> reflectionShaderOptions{L"-enable-16bit-types"};
    m_pPipelineObj = PipelineObject::CreatePipelineObject(L"LightingRenderModule_PipelineObj", psoDesc,
        m_pReflectionMaterials ? &reflectionShaderOptions : nullptr);
    if (m_pReflectionQueues) m_pReflectionQueues->Build(defineList, m_pRootSignature);
#else
    m_pPipelineObj = PipelineObject::CreatePipelineObject(L"LightingRenderModule_PipelineObj", psoDesc);
#endif


    // Create parameter set to bind constant buffer and texture
    m_pParameters = ParameterSet::CreateParameterSet(m_pRootSignature);

    // Update necessary scene frame information
    m_pParameters->SetRootConstantBufferResource(GetDynamicBufferPool()->GetResource(), sizeof(SceneInformation), 0);
    m_pParameters->SetRootConstantBufferResource(GetDynamicBufferPool()->GetResource(), sizeof(SceneLightingInformation), 1);
    m_pParameters->SetRootConstantBufferResource(GetDynamicBufferPool()->GetResource(), sizeof(LightingCBData), 2);

    m_pParameters->SetTextureSRV(m_pDiffuseTexture,             ViewDimension::Texture2D, 0);
    m_pParameters->SetTextureSRV(m_pNormalTexture,              ViewDimension::Texture2D, 1);
    m_pParameters->SetTextureSRV(m_pAoRoughnessMetallicTexture, ViewDimension::Texture2D, 2);
    m_pParameters->SetTextureSRV(m_pDepthTexture,               ViewDimension::Texture2D, 3);

    m_pParameters->SetTextureUAV(m_pRenderTarget,               ViewDimension::Texture2D, 0);
#if defined(_VK)
    if (m_pShadowSurvey)
        m_pParameters->SetBufferUAV(m_pShadowSurvey->counters, 4);
    if (m_pReflectionHierarchy)
        m_pParameters->SetTextureSRV(m_pReflectionHierarchy->texture, ViewDimension::Texture2D, 11 + MAX_SHADOW_MAP_TEXTURES_COUNT);
    if (m_pReflectionQueues) m_pReflectionQueues->Bind(m_pParameters);
    if (m_pShadowDenoiser)
    {
        m_pParameters->SetTextureSRV(denoise || custom ? m_pShadowDenoiser->output : m_pShadowDenoiser->hitMask,
                                    ViewDimension::Texture2D, 8 + MAX_SHADOW_MAP_TEXTURES_COUNT);
        if (m_pShadowDenoiser->hitMask)
            m_pParameters->SetTextureUAV(m_pShadowDenoiser->hitMask, ViewDimension::Texture2D, 1);
        if (classify)
        {
            m_pParameters->SetBufferUAV(m_pShadowDenoiser->dispatchArgs, 2);
            m_pParameters->SetBufferSRV(m_pShadowDenoiser->tiles, 9 + MAX_SHADOW_MAP_TEXTURES_COUNT);
            m_pParameters->SetBufferSRV(m_pShadowDenoiser->tileCount, 10 + MAX_SHADOW_MAP_TEXTURES_COUNT);
        }
        if (classifyInline)
        {
            m_pParameters->SetTextureSRV(m_pShadowDenoiser->activeMask, ViewDimension::Texture2D, 12 + MAX_SHADOW_MAP_TEXTURES_COUNT);
            m_pParameters->SetTextureUAV(m_pShadowDenoiser->activeMask, ViewDimension::Texture2D, 3);
        }
        if (custom)
        {
            m_pParameters->SetTextureUAV(m_pShadowDenoiser->visibility, ViewDimension::Texture2D, 5);
            if (classifyInline)
                m_pParameters->SetTextureSRV(m_pShadowDenoiser->hitMask, ViewDimension::Texture2D, 13 + MAX_SHADOW_MAP_TEXTURES_COUNT);
            if (custom > 1)
            {
                m_pParameters->SetTextureSRV(m_pShadowDenoiser->visibility, ViewDimension::Texture2D, 14 + MAX_SHADOW_MAP_TEXTURES_COUNT);
                m_pParameters->SetTextureUAV(m_pShadowDenoiser->output, ViewDimension::Texture2D, 6);
            }
            if (custom == 4)
            {
                m_pParameters->SetTextureSRV(m_pShadowDenoiser->history[1], ViewDimension::Texture2D, 15 + MAX_SHADOW_MAP_TEXTURES_COUNT);
                m_pParameters->SetTextureSRV(m_pShadowDenoiser->motion, ViewDimension::Texture2D, 16 + MAX_SHADOW_MAP_TEXTURES_COUNT);
            }
        }
    }
#endif

    ShadowMapResourcePool* pShadowMapResourcePool = GetFramework()->GetShadowMapResourcePool();
    for (uint32_t i = 0; i < pShadowMapResourcePool->GetRenderTargetCount(); ++i)
    {
        m_pParameters->SetTextureSRV(pShadowMapResourcePool->GetRenderTarget(i), ViewDimension::Texture2D, 7 + i);
    }

    m_IBLFactor = GetConfig()->StartupContent.IBLFactor;
    // Register UI for Tone mapping as part of post processing
    UISection* uiSection = GetUIManager()->RegisterUIElements("Lighting");
    if (uiSection)
    {
        uiSection->RegisterUIElement<UISlider<float>>(
            "IBLFactor", m_IBLFactor, 0.0f, 1.0f,
            [this](float cur, float) {
                GetScene()->SetIBLFactor(cur);
            });
    }

    // We are now ready for use
    SetModuleReady(true);
}

LightingRenderModule::~LightingRenderModule()
{
#if defined(_VK)
    delete m_pShadowSurvey;
    delete m_pReflectionHierarchy;
    delete m_pReflectionQueues;
    delete m_pReflectionMaterials;
    delete m_pShadowDenoiser;
#endif
    delete m_pRootSignature;
    delete m_pPipelineObj;
    delete m_pParameters;
}

void LightingRenderModule::Execute(double, CommandList* pCmdList)
{
#if defined(_VK)
    if (m_pShadowDenoiser && GetConfig()->EnableBenchmark && GetFramework()->GetBenchmarkSimulationFrame() == 30)
    {
        const auto& lights = GetScene()->GetSceneLightInfo();
        int directional = 0;
        for (int i = 0; i < lights.LightCount; ++i)
            directional += lights.LightInfo[i].Type == static_cast<int>(LightType::Directional);
        CAUDRON_LOG_INFO(L"FidelityFX shadow mask lights: %d directional, %d total", directional, lights.LightCount);
    }
    if (m_RayTracedShadows)
    {
        const auto* tlas = GetScene()->GetASManager()->GetTLAS();
        const auto* nativeTlas = static_cast<const TLASInternal*>(tlas);
        if (!nativeTlas->IsBuilt())
            return;
        // Per-frame texture writes rotate the Vulkan descriptor set. Update the TLAS in that set too.
        m_pParameters->SetAccelerationStructure(tlas, 7 + MAX_SHADOW_MAP_TEXTURES_COUNT);
    }
#endif
    if(GetScene()->GetBRDFLutTexture())
    {
        m_pParameters->SetTextureSRV(GetScene()->GetBRDFLutTexture(), ViewDimension::Texture2D, 4);
    }
    if(GetScene()->GetIBLTexture(IBLTexture::Irradiance))
    {
        m_pParameters->SetTextureSRV(GetScene()->GetIBLTexture(IBLTexture::Irradiance), ViewDimension::TextureCube, 5);
    }
    if(GetScene()->GetIBLTexture(IBLTexture::Prefiltered))
    {
        m_pParameters->SetTextureSRV(GetScene()->GetIBLTexture(IBLTexture::Prefiltered), ViewDimension::TextureCube, 6);
    }

    if (GetScene()->GetScreenSpaceShadowTexture())
    {
        // Store screenSpaceShadowTexture at index 0 in the shadow maps array
        m_pParameters->SetTextureSRV(GetScene()->GetScreenSpaceShadowTexture(), ViewDimension::Texture2D, 7);
    }
    else
    {
        ShadowMapResourcePool* pShadowMapResourcePool = GetFramework()->GetShadowMapResourcePool();
        if (pShadowMapResourcePool->GetRenderTargetCount() > m_ShadowMapCount)
        {
            CauldronAssert(ASSERT_CRITICAL,
                           pShadowMapResourcePool->GetRenderTargetCount() <= MAX_SHADOW_MAP_TEXTURES_COUNT,
                           L"Lighting Render Module can only support up to %d shadow maps. There are currently %d shadow maps",
                           MAX_SHADOW_MAP_TEXTURES_COUNT,
                           pShadowMapResourcePool->GetRenderTargetCount());
            for (uint32_t i = m_ShadowMapCount; i < pShadowMapResourcePool->GetRenderTargetCount(); ++i)
            {
                m_pParameters->SetTextureSRV(pShadowMapResourcePool->GetRenderTarget(i), ViewDimension::Texture2D, 7 + i);
            }
        }
    }

    GPUScopedProfileCapture sampleMarker(pCmdList, L"Lighting");

    // Render modules expect resources coming in/going out to be in a shader read state
    std::vector<Barrier> barriers;
    barriers.push_back(Barrier::Transition(m_pRenderTarget->GetResource(),
        ResourceState::NonPixelShaderResource | ResourceState::PixelShaderResource,
        ResourceState::RenderTargetResource));
    ResourceBarrier(pCmdList, static_cast<uint32_t> (barriers.size()), barriers.data());

    float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    ResourceViewInfo viewInfo = m_pRenderTargetRasterView->GetResourceView();
    ClearRenderTarget(pCmdList, &viewInfo, clearColor);

    barriers.clear();
    barriers.push_back(Barrier::Transition(m_pRenderTarget->GetResource(),
        ResourceState::RenderTargetResource,
        ResourceState::UnorderedAccess));
    ResourceBarrier(pCmdList, static_cast<uint32_t> (barriers.size()), barriers.data());

    // Update necessary scene frame information
    BufferAddressInfo sceneBuffers[2];
    sceneBuffers[0] = GetDynamicBufferPool()->AllocConstantBuffer(sizeof(SceneInformation), reinterpret_cast<const void*>(&GetScene()->GetSceneInfo()));
    sceneBuffers[1] = GetDynamicBufferPool()->AllocConstantBuffer(sizeof(SceneLightingInformation), reinterpret_cast<const void*>(&GetScene()->GetSceneLightInfo()));
    m_pParameters->UpdateRootConstantBuffer(&sceneBuffers[0], 0);
    m_pParameters->UpdateRootConstantBuffer(&sceneBuffers[1], 1);

    // Allocate a dynamic constant buffers and set
    m_LightingConstantData.IBLFactor = GetScene()->GetIBLFactor();
    m_LightingConstantData.SpecularIBLFactor = GetScene()->GetSpecularIBLFactor();
    m_LightingConstantData.ShadowSampleFrame = GetFramework()->GetBenchmarkSimulationFrame();
    if (!GetConfig()->EnableBenchmark)
        m_LightingConstantData.ShadowSampleFrame = static_cast<uint32_t>(GetFramework()->GetFrameID());

    // Scale the work accordingly
    const ResolutionInfo& resInfo = GetFramework()->GetResolutionInfo();
    uint32_t dispatchWidth = 0;
    uint32_t dispatchHeight = 0;
    if (GetFramework()->GetUpscalingState() == UpscalerState::PreUpscale)
    {
        dispatchWidth = resInfo.RenderWidth;
        dispatchHeight = resInfo.RenderHeight;
    }
    else
    {
        dispatchWidth = resInfo.UpscaleWidth;
        dispatchHeight = resInfo.UpscaleHeight;
    }

#if defined(_VK)
    if (m_pShadowDenoiser)
        m_LightingConstantData.ShadowHistoryValid = m_pShadowDenoiser->PrepareHistory(
            m_pParameters, dispatchWidth, dispatchHeight, m_LightingConstantData.ShadowSampleFrame);
#endif
    BufferAddressInfo bufferInfo = GetDynamicBufferPool()->AllocConstantBuffer(sizeof(LightingCBData), &m_LightingConstantData);
    m_pParameters->UpdateRootConstantBuffer(&bufferInfo, 2);
    const uint32_t numGroupX = DivideRoundingUp(dispatchWidth, g_NumThreadX);
    const uint32_t numGroupY = DivideRoundingUp(dispatchHeight, g_NumThreadY);
#if defined(_VK)
    if (m_pReflectionHierarchy)
        m_pReflectionHierarchy->Execute(pCmdList, dispatchWidth, dispatchHeight);
    if (m_pReflectionMaterials)
        m_pReflectionMaterials->Prepare(pCmdList, m_pParameters, m_pDiffuseTexture);
    if (m_pReflectionQueues)
        m_pReflectionQueues->Execute(pCmdList, m_pParameters, dispatchWidth, dispatchHeight);
    if (m_pShadowDenoiser)
        m_pShadowDenoiser->Execute(pCmdList, m_pParameters, m_pNormalTexture, m_pDepthTexture, dispatchWidth, dispatchHeight);
    if (m_pShadowSurvey)
        m_pShadowSurvey->Execute(pCmdList, m_pParameters, numGroupX, numGroupY);
#endif
    m_pParameters->Bind(pCmdList, m_pPipelineObj);
    SetPipelineState(pCmdList, m_pPipelineObj);
    {
        GPUScopedProfileCapture lighting(pCmdList, m_RayTracedShadows ? L"RT lighting dispatch" : L"Raster lighting dispatch");
        Dispatch(pCmdList, numGroupX, numGroupY, 1);
    }

    // Render modules expect resources coming in/going out to be in a shader read state
    auto barrier = Barrier::Transition(m_pRenderTarget->GetResource(), ResourceState::UnorderedAccess, ResourceState::NonPixelShaderResource | ResourceState::PixelShaderResource);
    ResourceBarrier(pCmdList, 1, &barrier);
}
