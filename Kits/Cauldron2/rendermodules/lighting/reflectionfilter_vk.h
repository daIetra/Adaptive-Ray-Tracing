#pragma once

#include "legacy_vk/reflection_denoiser.h"

struct VkReflectionFilter
{
    HMODULE library = nullptr;
    legacy_vk::CreateReflectionDenoiser create = nullptr;
    legacy_vk::DestroyShadowDenoiser destroy = nullptr;
    legacy_vk::DispatchReflectionDenoiser dispatch = nullptr;
    void* context = nullptr;
    const Texture* depth;
    const Texture* normals;
    const Texture* motion;
    const Texture* history;
    const Texture* varianceA;
    const Texture* varianceB;
    const Texture* roughness;
    const Texture* output;
    const Buffer* tiles;
    const Buffer* arguments;
    uint32_t width = 0, height = 0, frame = 0;
    const bool tiles2D;

    VkReflectionFilter(const std::wstring& libraryPath, const Texture* gbufferNormal, bool useTiles2D)
        : normals(gbufferNormal), tiles2D(useTiles2D)
    {
        library = LoadLibraryExW(libraryPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        CauldronAssert(ASSERT_CRITICAL, library, L"Could not load the Vulkan Reflection Denoiser bridge");
        create = reinterpret_cast<legacy_vk::CreateReflectionDenoiser>(
            GetProcAddress(library, "CauldronCreateReflectionDenoiserWithNormalFormat"));
        destroy = reinterpret_cast<legacy_vk::DestroyShadowDenoiser>(GetProcAddress(library, "CauldronDestroyReflectionDenoiser"));
        dispatch = reinterpret_cast<legacy_vk::DispatchReflectionDenoiser>(GetProcAddress(library, "CauldronDispatchReflectionDenoiser"));
        CauldronAssert(ASSERT_CRITICAL, create && destroy && dispatch, L"Invalid Vulkan Reflection Denoiser bridge");
        const bool usesTileHeader = GetProcAddress(library, "CauldronReflectionDenoiserTileHeader") != nullptr;
        CauldronAssert(ASSERT_CRITICAL, usesTileHeader == tiles2D, L"Reflection Denoiser tile layout does not match the bridge");
        motion = GetFramework()->GetRenderTexture(L"GBufferMotionVectorRT");
        CauldronAssert(ASSERT_CRITICAL, motion != nullptr, L"HSR denoising needs G-buffer motion vectors");
        const auto& res = GetFramework()->GetResolutionInfo();
        const auto resize = +[](TextureDesc& resized, uint32_t, uint32_t, uint32_t w, uint32_t h) {
            resized.Width = w; resized.Height = h;
        };
        const auto texture = [&](const wchar_t* name, ResourceFormat format, ResourceState state) {
            auto desc = TextureDesc::Tex2D(name, format, res.RenderWidth, res.RenderHeight,
                1, 1, ResourceFlags::AllowUnorderedAccess);
            return GetDynamicResourcePool()->CreateTexture(&desc, state, resize);
        };
        constexpr auto write = ResourceState::UnorderedAccess;
        constexpr auto read = ResourceState::NonPixelShaderResource;
        history = texture(L"HSR radiance scratch", ResourceFormat::RGBA16_FLOAT, write);
        varianceA = texture(L"HSR variance 0", ResourceFormat::R16_FLOAT, write);
        varianceB = texture(L"HSR variance 1", ResourceFormat::R16_FLOAT, write);
        roughness = texture(L"HSR extracted roughness", ResourceFormat::R8_UNORM, read);
        depth = texture(L"HSR depth for history", ResourceFormat::R32_FLOAT, read);
        output = texture(L"HSR denoised radiance", ResourceFormat::RGBA16_FLOAT, read);
        BufferDesc buffer{};
        buffer.Type = BufferType::Data;
        buffer.Stride = sizeof(uint32_t);
        buffer.Flags = ResourceFlags::AllowUnorderedAccess;
        buffer.Name = L"HSR denoiser tiles";
        const auto tileResize = +[](BufferDesc& resized, uint32_t, uint32_t, uint32_t w, uint32_t h) {
            resized.Size = (1 + DivideRoundingUp(w, 8u) * DivideRoundingUp(h, 8u)) * sizeof(uint32_t);
        };
        tileResize(buffer, 0, 0, res.RenderWidth, res.RenderHeight);
        tiles = GetDynamicResourcePool()->CreateBuffer(&buffer, write, tileResize);
        buffer.Name = L"HSR denoiser indirect arguments";
        buffer.Size = 6 * sizeof(uint32_t);
        buffer.Flags = buffer.Flags | ResourceFlags::AllowIndirect;
        arguments = GetDynamicResourcePool()->CreateBuffer(&buffer, ResourceState::IndirectArgument);
    }

    ~VkReflectionFilter()
    {
        if (context) destroy(context);
        if (library) FreeLibrary(library);
    }

    void Execute(CommandList* commands, const Texture* raw, uint32_t w, uint32_t h)
    {
        GPUScopedProfileCapture marker(commands, L"HSR AMD Reflection Denoiser");
        constexpr auto write = ResourceState::UnorderedAccess;
        constexpr auto read = ResourceState::NonPixelShaderResource;
        const auto cmd = commands->GetImpl()->VKCmdBuffer();
        if (width != w || height != h)
        {
            if (context)
            {
                GetDevice()->FlushAllCommandQueues();
                destroy(context);
                context = nullptr;
            }
            auto* device = GetDevice()->GetImpl();
            const auto normalFormat = normals->GetResource()->GetImpl()->GetImageCreateInfo().format;
            const auto code = create(device->VKDevice(), device->VKPhysicalDevice(), w, h, GetConfig()->InvertedDepth,
                normalFormat, &context);
            CauldronAssert(ASSERT_CRITICAL, code == 0 && context, L"AMD Reflection Denoiser creation failed (0x%x)", code);
            width = w;
            height = h;
            frame = 0;
            for (const auto* texture : {history, varianceA, varianceB})
            {
                auto before = Barrier::Transition(texture->GetResource(), write, ResourceState::CopyDest);
                ResourceBarrier(commands, 1, &before);
                const VkClearColorValue zero{};
                const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage(cmd, texture->GetResource()->GetImpl()->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
                auto after = Barrier::Transition(texture->GetResource(), ResourceState::CopyDest, write);
                ResourceBarrier(commands, 1, &after);
            }
        }
        auto toWrite = Barrier::Transition(output->GetResource(), read, write);
        ResourceBarrier(commands, 1, &toWrite);
        const auto image = [](const Texture* texture) -> legacy_vk::Image {
            const auto* resource = texture->GetResource()->GetImpl();
            return {resource->GetImage(), resource->GetImageCreateInfo()};
        };
        const auto buffer = [](const Buffer* value) -> legacy_vk::Buffer {
            const auto* resource = value->GetResource()->GetImpl();
            return {resource->GetBuffer(), resource->GetBufferCreateInfo(), value->GetDesc().Stride};
        };
        legacy_vk::ReflectionFrame current{};
        current.commandBuffer = cmd;
        current.depth = image(depth);
        current.motion = image(motion);
        current.normals = image(normals);
        current.radiance = image(raw);
        current.history = image(history);
        current.varianceA = image(varianceA);
        current.varianceB = image(varianceB);
        current.roughness = image(roughness);
        current.output = image(output);
        current.tiles = buffer(tiles);
        current.arguments = buffer(arguments);
        current.width = w;
        current.height = h;
        current.frame = frame++;
        const auto* camera = GetScene()->GetCurrentCamera();
        memcpy(current.invProjection, &camera->GetInverseProjection(), sizeof(current.invProjection));
        memcpy(current.invView, &camera->GetInverseView(), sizeof(current.invView));
        memcpy(current.previousViewProjection, &camera->GetPreviousViewProjection(), sizeof(current.previousViewProjection));
        struct Timings { CommandList* commands; ProfileCapture capture{}; } timings{commands};
        const auto callback = +[](void* data, const char* label) {
            auto& timing = *static_cast<Timings*>(data);
            if (label)
            {
                wchar_t wide[64]{};
                MultiByteToWideChar(CP_UTF8, 0, label, -1, wide, static_cast<int>(std::size(wide)));
                timing.capture = GetProfiler()->BeginGPU(timing.commands, wide);
            }
            else
                GetProfiler()->EndGPU(timing.commands, timing.capture);
        };
        const auto code = dispatch(context, current, GetConfig()->EnableBenchmark ? callback : nullptr, &timings);
        CauldronAssert(ASSERT_CRITICAL, code == 0, L"AMD Reflection Denoiser dispatch failed (0x%x)", code);
        auto ready = Barrier::Transition(output->GetResource(), write, read);
        ResourceBarrier(commands, 1, &ready);
    }
};
