#pragma once

#include "../../framework/core/contentloader.h"
#include "../../framework/render/material.h"
#include "../../framework/render/mesh.h"
#include "../../framework/render/vk/buffer_vk.h"
#include "../../framework/render/vk/parameterset_vk.h"
#include <mutex>

struct LightingRenderModule::VkReflectionMaterials final : cauldron::ContentListener
{
    struct Range { uint32_t first = 0, count = 0; };
    struct alignas(16) SurfaceData
    {
        std::array<float, 4> albedo{}, emissive{}, pbr{};
        uint64_t indices = 0, positions = 0, normals = 0, uv[2]{}, padding = 0;
        std::array<uint32_t, 4> strides{};
        std::array<int32_t, 4> textures{-1, -1, -1, -1};
        std::array<uint32_t, 4> uvSets{};
    };
    static_assert(offsetof(SurfaceData, strides) == 96 && sizeof(SurfaceData) == 144);
    static constexpr uint32_t meshSlot = 17 + MAX_SHADOW_MAP_TEXTURES_COUNT;
    static constexpr uint32_t surfaceSlot = meshSlot + 1;
    static constexpr uint32_t textureSlot = surfaceSlot + 1;
    static constexpr uint32_t textureCapacity = 256;

    std::mutex mutex;
    std::vector<cauldron::Mesh*> meshes{nullptr};
    std::vector<uint32_t> freeIndices;
    std::unique_ptr<cauldron::Buffer> ranges, surfaces;
    uint32_t previousTextureCount = 0;
    bool dirty = true;

    VkReflectionMaterials() { GetContentManager()->AddContentListener(this); }
    ~VkReflectionMaterials() { GetContentManager()->RemoveContentListener(this); }

    void OnNewContentLoaded(cauldron::ContentBlock* block) override
    {
        std::lock_guard lock(mutex);
        for (auto* mesh : block->Meshes)
        {
            const auto index = freeIndices.empty() ? static_cast<uint32_t>(meshes.size()) : freeIndices.back();
            CauldronAssert(ASSERT_CRITICAL, index <= 0xffffffu, L"Reflection geometry exceeds Vulkan instance index range.");
            if (freeIndices.empty())
                meshes.push_back(mesh);
            else
            {
                meshes[index] = mesh;
                freeIndices.pop_back();
            }
            mesh->SetReflectionMeshIndex(index);
        }
        dirty |= !block->Meshes.empty();
    }

    void OnContentUnloaded(cauldron::ContentBlock* block) override
    {
        std::lock_guard lock(mutex);
        for (const auto* mesh : block->Meshes)
        {
            const auto index = mesh->GetRayHitMeshIndex();
            if (index && index < meshes.size() && meshes[index] == mesh)
            {
                meshes[index] = nullptr;
                freeIndices.push_back(index);
                dirty = true;
            }
        }
    }

    static uint64_t Address(const cauldron::Buffer* buffer)
    {
        return buffer ? buffer->GetResource()->GetImpl()->GetDeviceAddress() : 0;
    }

    void Prepare(cauldron::CommandList* commands, cauldron::ParameterSet* parameters, const cauldron::Texture* fallback)
    {
        using namespace cauldron;
        std::lock_guard lock(mutex);
        if (!dirty) return;
        GetDevice()->FlushAllCommandQueues();
        GPUScopedProfileCapture marker(commands, L"HSR material table upload");
        std::vector<Range> meshData(meshes.size());
        std::vector<SurfaceData> geometry;
        std::vector<const Texture*> textures;
        bool overflow = false;
        const auto textureIndex = [&](const TextureInfo* info) -> int32_t {
            if (!info || !info->pTexture || info->UVSet > 1) return -1;
            const auto it = std::find(textures.begin(), textures.end(), info->pTexture);
            if (it != textures.end()) return static_cast<int32_t>(it - textures.begin());
            if (textures.size() == textureCapacity)
            {
                overflow = true;
                return -1;
            }
            textures.push_back(info->pTexture);
            return static_cast<int32_t>(textures.size() - 1);
        };
        for (size_t meshIndex = 1; meshIndex < meshes.size(); ++meshIndex)
        {
            const auto* mesh = meshes[meshIndex];
            if (!mesh) continue;
            const auto first = static_cast<uint32_t>(geometry.size());
            for (uint32_t i = 0; i < mesh->GetNumSurfaces(); ++i)
            {
                const auto* surface = mesh->GetSurface(i);
                if (surface->HasTranslucency()) continue; // Same geometry order as BLASInternal::AddGeometry.
                const auto* material = surface->GetMaterial();
                auto& row = geometry.emplace_back();
                const auto index = surface->GetIndexBuffer();
                row.indices = Address(index.pBuffer);
                row.strides[0] = index.IndexFormat == ResourceFormat::R16_UINT ? 2 : 4;
                const auto stream = [&](VertexAttributeType type, uint64_t& address) {
                    const auto& vb = surface->GetVertexBuffer(type);
                    address = Address(vb.pBuffer);
                    return vb.pBuffer ? static_cast<uint32_t>(vb.pBuffer->GetAddressInfo().GetImpl()->StrideInBytes) : 0u;
                };
                row.strides[1] = stream(VertexAttributeType::Position, row.positions);
                row.strides[2] = stream(VertexAttributeType::Normal, row.normals);
                row.strides[3] = surface->GetVertexBuffer(VertexAttributeType::Position).Count;
                // glTF float UV streams have identical attribute layout across both channels.
                for (uint32_t uv = 0; uv < 2; ++uv)
                {
                    const auto stride = stream(uv ? VertexAttributeType::Texcoord1 : VertexAttributeType::Texcoord0, row.uv[uv]);
                    if (stride != 8) row.uv[uv] = 0;
                }
                if (row.strides[2] != 12) row.normals = 0;
                const auto albedo = material->GetAlbedoColor();
                const auto emissive = material->GetEmissiveColor();
                const auto pbr = material->GetPBRInfo();
                memcpy(row.albedo.data(), math::toFloatPtr(albedo), 16);
                memcpy(row.emissive.data(), math::toFloatPtr(emissive), 16);
                row.pbr = {material->HasPBRMetalRough() ? pbr.getX() : 0.f,
                    material->HasPBRMetalRough() ? pbr.getY() : 1.f - pbr.getW(),
                    mesh->HasAnimatedBlas() ? 1.f : 0.f, static_cast<float>(index.Count / 3u)};
                const TextureClass channels[] = {TextureClass::Albedo, TextureClass::Emissive, TextureClass::MetalRough};
                for (uint32_t channel = 0; channel < std::size(channels); ++channel)
                {
                    const auto* info = material->GetTextureInfo(channels[channel]);
                    row.textures[channel] = textureIndex(info);
                    if (row.textures[channel] >= 0) row.uvSets[channel] = info->UVSet;
                }
            }
            meshData[meshIndex] = {first, static_cast<uint32_t>(geometry.size()) - first};
        }
        if (geometry.empty()) geometry.emplace_back();
        const auto upload = [&](const auto& data, const wchar_t* name) {
            BufferDesc desc{};
            desc.Type = BufferType::Data;
            desc.Name = name;
            desc.Stride = sizeof(data.front());
            desc.Size = static_cast<uint32_t>(desc.Stride * data.size());
            std::unique_ptr<Buffer> buffer(Buffer::CreateBufferResource(&desc, ResourceState::CopyDest));
            buffer->CopyData(data.data(), desc.Size);
            auto ready = Barrier::Transition(buffer->GetResource(), ResourceState::CopyDest, ResourceState::NonPixelShaderResource);
            ResourceBarrier(commands, 1, &ready);
            return buffer;
        };
        ranges = upload(meshData, L"HSR mesh ranges");
        surfaces = upload(geometry, L"HSR surface materials");
        const auto count = static_cast<uint32_t>(textures.size());
        static_cast<ParameterSetInternal*>(parameters)->WriteAllBufferedSetsAfterIdle([&](ParameterSetInternal& bindings) {
            bindings.SetBufferSRV(ranges.get(), meshSlot);
            bindings.SetBufferSRV(surfaces.get(), surfaceSlot);
            for (uint32_t i = 0; i < (std::max)(count, previousTextureCount); ++i)
                bindings.SetTextureSRV(i < count ? textures[i] : fallback, ViewDimension::Texture2D, textureSlot + i);
        });
        previousTextureCount = count;
        if (overflow) CauldronWarning(L"HSR material textures exceed the descriptor budget. Extra textures use factors.");
        CAUDRON_LOG_INFO(L"HSR geometry table: %u mesh slots, %u surfaces, %u textures",
            static_cast<uint32_t>(meshData.size()), static_cast<uint32_t>(geometry.size()), count);
        dirty = false;
    }
};
