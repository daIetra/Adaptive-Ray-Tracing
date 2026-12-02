#pragma once

struct LightingRenderModule::VkReflectionQueues
{
    static constexpr uint32_t resultSlot = VkReflectionMaterials::textureSlot + VkReflectionMaterials::textureCapacity;
    static constexpr VkDeviceSize countBytes = 6 * sizeof(uint32_t);
    using Pipeline = std::unique_ptr<PipelineObject>;
    const Texture* raw = nullptr;
    const Buffer* counts = nullptr;
    const Buffer* active = nullptr;
    const Buffer* misses = nullptr;
    const Buffer* arguments = nullptr;
    Pipeline classify, prepare, screen, world;
    std::unique_ptr<VkReflectionFilter> filter;
    VkBuffer readback = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    VmaAllocationInfo memory{};
    const uint32_t surveyFrame;
    const uint32_t samples;
    const bool hybrid;
    const bool dense;
    bool surveyed = false;

    VkReflectionQueues(bool useScreen, bool fused, bool denseDispatch, uint32_t raySamples, uint32_t survey)
        : surveyFrame(survey), samples(raySamples), hybrid(useScreen), dense(denseDispatch)
    {
        const auto& res = GetFramework()->GetResolutionInfo();
        auto desc = TextureDesc::Tex2D(L"HSR radiance and distance", ResourceFormat::RGBA16_FLOAT,
            res.RenderWidth, res.RenderHeight, 1, 1, ResourceFlags::AllowUnorderedAccess);
        raw = GetDynamicResourcePool()->CreateTexture(&desc, ResourceState::NonPixelShaderResource,
            +[](TextureDesc& resized, uint32_t, uint32_t, uint32_t w, uint32_t h) { resized.Width = w; resized.Height = h; });
        BufferDesc buffer{};
        buffer.Type = BufferType::Data;
        buffer.Stride = sizeof(uint32_t);
        buffer.Flags = ResourceFlags::AllowUnorderedAccess;
        buffer.Name = L"HSR counters";
        buffer.Size = static_cast<uint32_t>(countBytes);
        if (!dense || surveyFrame)
            counts = GetDynamicResourcePool()->CreateBuffer(&buffer, ResourceState::CopyDest);
        if (!dense)
        {
            buffer.Name = L"HSR active pixels";
            const auto resize = +[](BufferDesc& resized, uint32_t, uint32_t, uint32_t w, uint32_t h) {
                resized.Size = w * h * resized.Stride;
            };
            resize(buffer, 0, 0, res.RenderWidth, res.RenderHeight);
            active = GetDynamicResourcePool()->CreateBuffer(&buffer, ResourceState::UnorderedAccess, resize);
            if (useScreen && !fused)
            {
                buffer.Name = L"HSR hardware fallback pixels";
                misses = GetDynamicResourcePool()->CreateBuffer(&buffer, ResourceState::UnorderedAccess, resize);
            }
            buffer.Name = L"HSR indirect arguments";
            buffer.Size = 6 * sizeof(uint32_t);
            buffer.Flags = buffer.Flags | ResourceFlags::AllowIndirect;
            arguments = GetDynamicResourcePool()->CreateBuffer(&buffer, ResourceState::IndirectArgument);
        }
        if (surveyFrame)
        {
            VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size = countBytes;
            info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            VmaAllocationCreateInfo host{};
            host.usage = VMA_MEMORY_USAGE_AUTO;
            host.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            const auto code = vmaCreateBuffer(GetDevice()->GetImpl()->GetVmaAllocator(), &info, &host,
                &readback, &allocation, &memory);
            CauldronAssert(ASSERT_CRITICAL, code == VK_SUCCESS && memory.pMappedData, L"Cannot allocate HSR survey");
        }
    }

    ~VkReflectionQueues()
    {
        if (!allocation) return;
        auto allocator = GetDevice()->GetImpl()->GetVmaAllocator();
        if (surveyed && vmaInvalidateAllocation(allocator, allocation, 0, VK_WHOLE_SIZE) == VK_SUCCESS)
        {
            uint32_t value[6]{};
            memcpy(value, memory.pMappedData, sizeof(value));
            const uint32_t hardware = hybrid ? value[1] : value[0] * samples;
            CAUDRON_LOG_INFO(L"HSR survey frame=%u active=%u screenHits=%u hardwareRays=%u hardwareHits=%u offscreenHits=%u denoiseTiles=%u shadedHits=%u",
                surveyFrame, value[0], hybrid ? value[0] - value[1] : 0u, hardware, value[2], value[3], value[4], value[5]);
        }
        vmaDestroyBuffer(allocator, readback, allocation);
    }

    void AddBindings(RootSignatureDesc& desc) const
    {
        if (counts) desc.AddBufferUAVSet(7, ShaderBindStage::Compute, 1);
        if (active) desc.AddBufferUAVSet(8, ShaderBindStage::Compute, 1);
        if (misses) desc.AddBufferUAVSet(9, ShaderBindStage::Compute, 1);
        if (arguments) desc.AddBufferUAVSet(10, ShaderBindStage::Compute, 1);
        desc.AddTextureUAVSet(11, ShaderBindStage::Compute, 1);
        desc.AddTextureSRVSet(resultSlot, ShaderBindStage::Compute, 1);
        if (filter)
        {
            desc.AddTextureUAVSet(12, ShaderBindStage::Compute, 1);
            desc.AddBufferUAVSet(13, ShaderBindStage::Compute, 1);
            desc.AddBufferUAVSet(14, ShaderBindStage::Compute, 1);
            desc.AddTextureUAVSet(15, ShaderBindStage::Compute, 1);
        }
    }

    void Bind(ParameterSet* set) const
    {
        if (counts) set->SetBufferUAV(counts, 7);
        if (active) set->SetBufferUAV(active, 8);
        if (misses) set->SetBufferUAV(misses, 9);
        if (arguments) set->SetBufferUAV(arguments, 10);
        set->SetTextureUAV(raw, ViewDimension::Texture2D, 11);
        set->SetTextureSRV(filter ? filter->output : raw, ViewDimension::Texture2D, resultSlot);
        if (filter)
        {
            set->SetTextureUAV(filter->roughness, ViewDimension::Texture2D, 12);
            set->SetBufferUAV(filter->tiles, 13);
            set->SetBufferUAV(filter->arguments, 14);
            set->SetTextureUAV(filter->depth, ViewDimension::Texture2D, 15);
        }
    }

    void Build(DefineList& defines, RootSignature* root)
    {
        const auto pipeline = [&](const wchar_t* name) {
            PipelineDesc desc;
            desc.SetRootSignature(root);
            desc.GetImpl()->m_AllowMdlas = true;
            auto shader = ShaderBuildDesc::Compute(L"lighting.hlsl", name, ShaderModel::SM6_5, &defines);
            desc.AddShaderDesc(shader);
            std::vector<const wchar_t*> options{L"-enable-16bit-types"};
            return Pipeline(PipelineObject::CreatePipelineObject(name, desc, &options));
        };
        if (dense)
        {
            world = pipeline(L"TraceAdaptiveReflectionCS");
            return;
        }
        classify = pipeline(L"ClassifyReflectionPixelsCS");
        prepare = pipeline(L"PrepareReflectionIndirectCS");
        if (misses) screen = pipeline(L"IntersectReflectionScreenCS");
        world = pipeline(L"IntersectReflectionWorldCS");
    }

    void FinishCounters(CommandList* commands)
    {
        if (!counts) return;
        constexpr auto write = ResourceState::UnorderedAccess;
        const auto cmd = commands->GetImpl()->VKCmdBuffer();
        auto counterState = write;
        if (surveyFrame && !surveyed && GetFramework()->GetBenchmarkSimulationFrame() == surveyFrame)
        {
            GPUScopedProfileCapture marker(commands, L"HSR survey");
            counterState = ResourceState::CopySource;
            auto copy = Barrier::Transition(counts->GetResource(), write, counterState);
            ResourceBarrier(commands, 1, &copy);
            const VkBufferCopy region{0, 0, countBytes};
            vkCmdCopyBuffer(cmd, counts->GetResource()->GetImpl()->GetBuffer(), readback, 1, &region);
            VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
            surveyed = true;
        }
        auto reset = Barrier::Transition(counts->GetResource(), counterState, ResourceState::CopyDest);
        ResourceBarrier(commands, 1, &reset);
    }

    void Execute(CommandList* commands, ParameterSet* parameters, uint32_t width, uint32_t height)
    {
        auto cmd = commands->GetImpl()->VKCmdBuffer();
        const auto bind = [&](const Pipeline& pipeline) {
            parameters->Bind(commands, pipeline.get());
            SetPipelineState(commands, pipeline.get());
        };
        constexpr auto write = ResourceState::UnorderedAccess;
        constexpr auto read = ResourceState::NonPixelShaderResource;
        const auto vkBuffer = [](const Buffer* buffer) { return buffer->GetResource()->GetImpl()->GetBuffer(); };
        if (dense)
        {
            GPUScopedProfileCapture marker(commands, L"HSR classify and trace");
            auto toWrite = Barrier::Transition(raw->GetResource(), read, write);
            ResourceBarrier(commands, 1, &toWrite);
            if (counts)
            {
                vkCmdFillBuffer(cmd, vkBuffer(counts), 0, countBytes, 0);
                auto ready = Barrier::Transition(counts->GetResource(), ResourceState::CopyDest, write);
                ResourceBarrier(commands, 1, &ready);
            }
            bind(world);
            Dispatch(commands, DivideRoundingUp(width, 8u), DivideRoundingUp(height, 8u), 1);
            auto visible = Barrier::Transition(raw->GetResource(), write, read);
            ResourceBarrier(commands, 1, &visible);
            FinishCounters(commands);
            return;
        }
        {
            GPUScopedProfileCapture marker(commands, L"HSR classify and clear");
            vkCmdFillBuffer(cmd, vkBuffer(counts), 0, countBytes, 0);
            Barrier ready[] = {
                Barrier::Transition(counts->GetResource(), ResourceState::CopyDest, write),
                Barrier::Transition(raw->GetResource(), read, write)};
            ResourceBarrier(commands, 2, ready);
            if (filter)
            {
                Barrier inputs[] = {Barrier::Transition(filter->roughness->GetResource(), read, write),
                    Barrier::Transition(filter->depth->GetResource(), read, write)};
                ResourceBarrier(commands, static_cast<uint32_t>(std::size(inputs)), inputs);
            }
            bind(classify);
            Dispatch(commands, DivideRoundingUp(width, 8u), DivideRoundingUp(height, 8u), 1);
            Barrier output[] = {Barrier::UAV(counts->GetResource()), Barrier::UAV(active->GetResource()), Barrier::UAV(raw->GetResource())};
            ResourceBarrier(commands, 3, output);
            if (filter)
            {
                Barrier inputs[] = {Barrier::Transition(filter->roughness->GetResource(), write, read),
                    Barrier::Transition(filter->depth->GetResource(), write, read),
                    Barrier::UAV(filter->tiles->GetResource())};
                ResourceBarrier(commands, static_cast<uint32_t>(std::size(inputs)), inputs);
            }
        }
        const auto dispatchArguments = [&](const wchar_t* label) {
            GPUScopedProfileCapture marker(commands, label);
            auto toWrite = Barrier::Transition(arguments->GetResource(), ResourceState::IndirectArgument, write);
            ResourceBarrier(commands, 1, &toWrite);
            if (filter)
            {
                auto denoise = Barrier::Transition(filter->arguments->GetResource(), ResourceState::IndirectArgument, write);
                ResourceBarrier(commands, 1, &denoise);
            }
            bind(prepare);
            Dispatch(commands, 1, 1, 1);
            auto toRead = Barrier::Transition(arguments->GetResource(), write, ResourceState::IndirectArgument);
            ResourceBarrier(commands, 1, &toRead);
            if (filter)
            {
                Barrier denoiserInputs[] = {
                    Barrier::Transition(filter->arguments->GetResource(), write, ResourceState::IndirectArgument),
                    Barrier::UAV(filter->tiles->GetResource())};
                ResourceBarrier(commands, static_cast<uint32_t>(std::size(denoiserInputs)), denoiserInputs);
            }
        };
        dispatchArguments(L"HSR prepare primary dispatch");
        if (screen)
        {
            {
                GPUScopedProfileCapture marker(commands, L"HSR screen march validate and shade");
                bind(screen);
                vkCmdDispatchIndirect(cmd, vkBuffer(arguments), 0);
                Barrier ready[] = {Barrier::UAV(counts->GetResource()), Barrier::UAV(misses->GetResource()), Barrier::UAV(raw->GetResource())};
                ResourceBarrier(commands, 3, ready);
            }
            dispatchArguments(L"HSR prepare hardware dispatch");
        }
        {
            GPUScopedProfileCapture marker(commands, L"HSR hardware intersect and shade");
            bind(world);
            vkCmdDispatchIndirect(cmd, vkBuffer(arguments), misses ? 3 * sizeof(uint32_t) : 0);
            auto visible = Barrier::Transition(raw->GetResource(), write, read);
            ResourceBarrier(commands, 1, &visible);
        }
        FinishCounters(commands);
        if (filter) filter->Execute(commands, raw, width, height);
    }
};
