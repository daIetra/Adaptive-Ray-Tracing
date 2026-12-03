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

#if defined(_VK)
#include "buffer_vk.h"
#include "commandlist_vk.h"
#include "device_vk.h"
#include "gpuresource_vk.h"
#include "profiler_vk.h"
#include "rtresources_vk.h"
#include "vk_amdx_multi_level_acceleration_structure.h"

#include "../../core/components/animationcomponent.h"
#include "../../core/components/meshcomponent.h"
#include "../../core/framework.h"
#include "../../core/scene.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace cauldron
{
    namespace
    {
        using Instance = VkAccelerationStructureInstanceKHR;

        Instance MakeInstance(const Mat4& transform, VkDeviceAddress address, uint32_t id)
        {
            Instance instance{};
            memcpy(&instance.transform, math::toFloatPtr(math::transpose(transform)), sizeof(instance.transform));
            instance.mask = 0xff;
            instance.instanceCustomIndex = id;
            instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
            instance.accelerationStructureReference = address;
            return instance;
        }

        void AsBarrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags srcAccess,
                       VkPipelineStageFlags dst, VkAccessFlags dstAccess)
        {
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, srcAccess, dstAccess};
            vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        }

        void UploadInstances(VkCommandBuffer cmd, const Buffer* buffer, const std::vector<Instance>& instances)
        {
            const auto* bytes = reinterpret_cast<const uint8_t*>(instances.data());
            const size_t size = instances.size() * sizeof(Instance);
            for (size_t offset = 0; offset < size; offset += 65536)
                vkCmdUpdateBuffer(cmd, buffer->GetResource()->GetImpl()->GetBuffer(), offset,
                                  std::min<size_t>(65536, size - offset), bytes + offset);
            AsBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_SHADER_READ_BIT);
        }

        struct Bounds
        {
            static constexpr float Infinity = std::numeric_limits<float>::infinity();
            std::array<float, 3> lower{Infinity, Infinity, Infinity};
            std::array<float, 3> upper{-Infinity, -Infinity, -Infinity};

            void Include(const Bounds& other)
            {
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    lower[axis] = (std::min)(lower[axis], other.lower[axis]);
                    upper[axis] = (std::max)(upper[axis], other.upper[axis]);
                }
            }

            Bounds Transform(const VkTransformMatrixKHR& transform) const
            {
                Bounds result;
                for (size_t row = 0; row < 3; ++row)
                {
                    result.lower[row] = result.upper[row] = transform.matrix[row][3];
                    for (size_t col = 0; col < 3; ++col)
                    {
                        const float a = transform.matrix[row][col] * lower[col];
                        const float b = transform.matrix[row][col] * upper[col];
                        result.lower[row] += (std::min)(a, b);
                        result.upper[row] += (std::max)(a, b);
                    }
                }
                return result;
            }

            float ProjectedArea() const
            {
                const float x = upper[0] - lower[0];
                const float y = upper[1] - lower[1];
                const float z = upper[2] - lower[2];
                return x * y + x * z + y * z;
            }
        };

        Bounds MeshBounds(const Mesh& mesh)
        {
            Bounds result;
            for (uint32_t i = 0; i < mesh.GetNumSurfaces(); ++i)
            {
                const auto* surface = mesh.GetSurface(i);
                if (surface->HasTranslucency())
                    continue;
                const auto center = surface->Center();
                const auto radius = surface->Radius();
                result.Include({{center.getX() - radius.getX(), center.getY() - radius.getY(), center.getZ() - radius.getZ()},
                                {center.getX() + radius.getX(), center.getY() + radius.getY(), center.getZ() + radius.getZ()}});
            }
            return result;
        }

        VkAccelerationStructureGeometryKHR InstanceGeometry(const Buffer* input)
        {
            VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
            geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
            geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
            geometry.geometry.instances.data.deviceAddress = input->GetResource()->GetImpl()->GetDeviceAddress();
            return geometry;
        }
    }

    Buffer* CreateScratchBuffer(uint64_t size, const std::wstring& name)
    {
        BufferDesc bufferDesc;
        bufferDesc.Type  = BufferType::Data;
        bufferDesc.Flags = ResourceFlags::AllowUnorderedAccess;
        bufferDesc.Size  = static_cast<uint32_t>(size);
        bufferDesc.Alignment = GetDevice()->GetImpl()->GetMinAccelerationStructureScratchOffsetAlignment();
        bufferDesc.Name  = name;

        return Buffer::CreateBufferResource(&bufferDesc, ResourceState::UnorderedAccess);
    }

    Buffer* CreateASBuffer(uint64_t size, const std::wstring& name)
    {
        BufferDesc bufferDesc;
        bufferDesc.Type  = BufferType::AccelerationStructure;
        bufferDesc.Flags = ResourceFlags::AllowUnorderedAccess;
        bufferDesc.Size  = static_cast<uint32_t>(size);
        bufferDesc.Name  = name;

        return Buffer::CreateBufferResource(&bufferDesc, ResourceState::RTAccelerationStruct);
    }

    //////////////////////////////////////////////////////////////////////////
    // BLAS

    BLAS* BLAS::CreateBLAS()
    {
        return new BLASInternal();
    }

    BLASInternal::~BLASInternal()
    {
        DeviceInternal* pDevice = GetDevice()->GetImpl();
        pDevice->GetDestroyAccelerationStructureKHR()(pDevice->VKDevice(), m_VKBLAS, nullptr);
    }

    void BLASInternal::Build(cauldron::CommandList* pCmdList)
    {
        VkAccelerationStructureBuildRangeInfoKHR* blasRanges[] = {m_VKRTBuildRangeInfos.data()};
        const VkCommandBuffer cmd = pCmdList->GetImpl()->VKCmdBuffer();
        auto build = m_VKRTAccelStructInputs;
        constexpr uint32_t RebuildInterval = 60;
        if (m_AllowRefit && (m_BuildCount++ % RebuildInterval != 0))
        {
            build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
            build.srcAccelerationStructure = m_VKBLAS;
        }
        AsBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                      VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                      (m_AllowRefit ? VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR : 0),
                  VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                      VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR,
                  VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                  VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
                      VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        GetDevice()->GetImpl()->GetCmdBuildAccelerationStructuresKHR()(cmd, 1, &build, blasRanges);
        AsBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                  VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                  VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    }

    void BLASInternal::AddGeometry(const Mesh* pMesh, const std::vector<VertexBufferInformation>& vertexPositions)
    {
        // A skinned mesh has a rest-pose BLAS and a separate BLAS backed by its skinned vertices.
        const auto& layout = GetConfig()->RayTracingLayout;
        m_AllowRefit = (layout == "classic-refit" || layout == "hybrid-refit") &&
                       pMesh->HasAnimatedBlas() && pMesh->GetStaticBlas() != this;
        VkAccelerationStructureGeometryKHR desc;
        desc.sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        desc.pNext        = nullptr;
        desc.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;


        for (uint32_t i = 0; i < (uint32_t)pMesh->GetNumSurfaces(); ++i)
        {
            const Surface*                 pSurface = pMesh->GetSurface(i);
            const VertexBufferInformation& vb       = vertexPositions.at(pSurface->GetSurfaceID());
            const IndexBufferInformation&  ib       = pSurface->GetIndexBuffer();

            //#pragma message(Reminder "Implement transparent geometry")

            // Only process opaque geometry
            if (pSurface->HasTranslucency())
                continue;
            desc.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
            desc.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
            desc.geometry.triangles.vertexData.deviceAddress = vb.pBuffer->GetResource()->GetImpl()->GetDeviceAddress();

            BufferAddressInfo addressInfo = vb.pBuffer->GetAddressInfo();
            desc.geometry.triangles.vertexStride              = addressInfo.GetImpl()->StrideInBytes;
            desc.geometry.triangles.maxVertex                 = vb.Count;
            desc.geometry.triangles.pNext                     = nullptr;
            desc.geometry.triangles.transformData.hostAddress = nullptr;


            if (vb.ResourceDataFormat == ResourceFormat::RGB32_FLOAT)
                desc.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
            else
                CauldronError(L"Unsupported resource format for ray tracing vertices");

            desc.geometry.triangles.indexData.deviceAddress    = ib.pBuffer->GetResource()->GetImpl()->GetDeviceAddress();

            switch (ib.IndexFormat)
            {
            case ResourceFormat::R16_UINT:
                desc.geometry.triangles.indexType = VK_INDEX_TYPE_UINT16;
                break;
            case ResourceFormat::R32_UINT:
                desc.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
                break;
            default:
                CauldronError(L"Unsupported resource format for ray tracing indices");
            }

            VkAccelerationStructureBuildRangeInfoKHR buildRangeInfo{};
            buildRangeInfo.primitiveCount  = ib.Count / 3;
            buildRangeInfo.primitiveOffset = 0;
            buildRangeInfo.firstVertex     = 0;
            buildRangeInfo.transformOffset = 0;

            m_VKRTBuildRangeInfos.push_back(buildRangeInfo);
            m_VKRTMaxPrimitives.push_back(ib.Count / 3);
            m_VKRTGeometries.push_back(desc);
        }
    }

    void BLASInternal::InitBufferResources()
    {
        // ------------------------- //
        // Get AS build Info
        // ------------------------- //
        m_VKRTAccelStructInputs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        m_VKRTAccelStructInputs.type  = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        m_VKRTAccelStructInputs.mode  = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        m_VKRTAccelStructInputs.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        if (m_AllowRefit)
            m_VKRTAccelStructInputs.flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
        m_VKRTAccelStructInputs.pNext = nullptr;
        m_VKRTAccelStructInputs.geometryCount = static_cast<uint32_t>(m_VKRTGeometries.size());
        m_VKRTAccelStructInputs.pGeometries   = m_VKRTGeometries.data();

        VkAccelerationStructureBuildSizesInfoKHR sizeInfo = {};
        sizeInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;

        DeviceInternal* pDevice = GetDevice()->GetImpl();
        pDevice->GetAccelerationStructureBuildSizesKHR()(
            pDevice->VKDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &m_VKRTAccelStructInputs, m_VKRTMaxPrimitives.data(), &sizeInfo);

        // ------------------------- //
        // Allocate Memory for AS
        // ------------------------- //
        const auto scratchBytes = m_AllowRefit ? (std::max)(sizeInfo.buildScratchSize, sizeInfo.updateScratchSize) :
                                                 sizeInfo.buildScratchSize;
        m_pScratchBuffer = CreateScratchBuffer(scratchBytes, L"AS::BLAS_ScratchBuffer");
        m_pBackingBuffer = CreateASBuffer(sizeInfo.accelerationStructureSize, L"AS::BLAS_BackingResource");

        // Create AS Handle
        VkAccelerationStructureCreateInfoKHR desc{};
        desc.sType  = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        desc.pNext  = nullptr;

        BufferAddressInfo addressInfo = m_pBackingBuffer->GetAddressInfo();
        desc.buffer = addressInfo.GetImpl()->Buffer;
        desc.size   = sizeInfo.accelerationStructureSize;
        desc.type   = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;

        pDevice->GetCreateAccelerationStructureKHR()(pDevice->VKDevice(), &desc, nullptr, &m_VKBLAS);
        VkAccelerationStructureDeviceAddressInfoKHR address{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
        address.accelerationStructure = m_VKBLAS;
        m_Address = pDevice->GetGetAccelerationStructureDeviceAddressKHR()(pDevice->VKDevice(), &address);

        m_VKRTAccelStructInputs.dstAccelerationStructure  = m_VKBLAS;
        m_VKRTAccelStructInputs.scratchData.deviceAddress = m_pScratchBuffer->GetResource()->GetImpl()->GetDeviceAddress();
    }

    //////////////////////////////////////////////////////////////////////////
    // TLAS

    TLAS* TLAS::CreateTLAS()
    {
        return new TLASInternal();
    }

    TLASInternal::TLASInternal() :
        TLAS(),
        m_BuildFlags((GetConfig()->RayTracingLayout == "classic-refit" || GetConfig()->RayTracingLayout == "hybrid-refit") ?
                         VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR : 0)
    {
        Reserve(1);
    }

    void TLASInternal::Reserve(uint32_t count)
    {
        if (count <= m_Capacity)
            return;
        CauldronAssert(ASSERT_CRITICAL, count <= MAX_INSTANCES, L"TLAS instance capacity exceeded");
        uint32_t capacity = 1;
        while (capacity < count)
            capacity *= 2;
        DeviceInternal* device = GetDevice()->GetImpl();
        if (m_VKTLAS)
        {
            GetDevice()->FlushAllCommandQueues();
            device->GetDestroyAccelerationStructureKHR()(device->VKDevice(), m_VKTLAS, nullptr);
            m_VKTLAS = VK_NULL_HANDLE;
            delete m_pInstanceBuffer;
            delete m_pScratchBuffer;
            delete m_pBackingBuffer;
        }

        BufferDesc instanceBufferDesc = {};
        instanceBufferDesc.Type       = BufferType::Data;
        instanceBufferDesc.Flags      = ResourceFlags::AllowUnorderedAccess;
        instanceBufferDesc.Size       = sizeof(Instance) * capacity;
        instanceBufferDesc.Name       = L"InstanceBuffer";
        m_pInstanceBuffer             = Buffer::CreateBufferResource(&instanceBufferDesc, ResourceState::CommonResource);
        const auto geometry = InstanceGeometry(m_pInstanceBuffer);
        VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        build.flags = m_BuildFlags;
        build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        build.geometryCount = 1;
        build.pGeometries = &geometry;
        VkAccelerationStructureBuildSizesInfoKHR size{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        device->GetAccelerationStructureBuildSizesKHR()(device->VKDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                                        &build, &capacity, &size);
        m_pScratchBuffer = CreateScratchBuffer(size.buildScratchSize, L"AS::TLAS_ScratchBuffer");
        m_pBackingBuffer = CreateASBuffer(size.accelerationStructureSize, L"AS::TLAS_BackingResource");
        VkAccelerationStructureCreateInfoKHR desc{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        desc.buffer = m_pBackingBuffer->GetAddressInfo().GetImpl()->Buffer;
        desc.size = size.accelerationStructureSize;
        desc.type = build.type;
        const auto result = device->GetCreateAccelerationStructureKHR()(device->VKDevice(), &desc, nullptr, &m_VKTLAS);
        CauldronAssert(ASSERT_CRITICAL, result == VK_SUCCESS, L"Failed to reserve TLAS backing.");
        m_Capacity = capacity;
        m_ResultBytes = size.accelerationStructureSize;
    }

    TLASInternal::~TLASInternal()
    {
        delete m_pInstanceBuffer;

        DeviceInternal* pDevice = GetDevice()->GetImpl();
        pDevice->GetDestroyAccelerationStructureKHR()(pDevice->VKDevice(), m_VKTLAS, nullptr);
    }

    void TLASInternal::Build(cauldron::CommandList* pCmdList)
    {
        if (m_VKInstances.empty())
        {
            m_Built = false;
            return;
        }
        if (m_Built && !m_ForceRebuild && m_PreviousInstances.size() == m_VKInstances.size() &&
            memcmp(m_PreviousInstances.data(), m_VKInstances.data(), m_VKInstances.size() * sizeof(Instance)) == 0)
            return;
        m_ForceRebuild = false;
        m_PreviousInstances = m_VKInstances;

        GPUScopedProfileCapture tlasMarker(pCmdList, L"TLAS::Build");

        // Update instances
        Reserve(static_cast<uint32_t>(m_VKInstances.size()));
        VkCommandBuffer cmd = pCmdList->GetImpl()->VKCmdBuffer();
        AsBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                      VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                  VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                  VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                  VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
                  VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        UploadInstances(cmd, m_pInstanceBuffer, m_VKInstances);

        // ------------------------- //
        // Get AS build Info
        // ------------------------- //
        VkAccelerationStructureGeometryKHR tlasGeometry{};
        tlasGeometry.sType                                   = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        tlasGeometry.geometryType                            = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        tlasGeometry.geometry.instances.sType                = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        tlasGeometry.geometry.instances.arrayOfPointers      = VK_FALSE;
        tlasGeometry.geometry.instances.data.deviceAddress   = m_pInstanceBuffer->GetResource()->GetImpl()->GetDeviceAddress();

        VkAccelerationStructureBuildGeometryInfoKHR asInputs = {};
        asInputs.sType                                       = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        asInputs.type                      = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        asInputs.flags                     = m_BuildFlags;
        asInputs.geometryCount                               = 1;
        asInputs.pGeometries                                 = &tlasGeometry;
        asInputs.mode                      = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        asInputs.pNext                     = nullptr;
        asInputs.dstAccelerationStructure  = m_VKTLAS;
        asInputs.scratchData.deviceAddress = m_pScratchBuffer->GetResource()->GetImpl()->GetDeviceAddress();

        VkAccelerationStructureBuildRangeInfoKHR tlasRangeInfo{};
        tlasRangeInfo.primitiveCount = static_cast<uint32_t>(m_VKInstances.size());

        VkAccelerationStructureBuildRangeInfoKHR* tlasRanges[] = {&tlasRangeInfo};

        GetDevice()->GetImpl()->GetCmdBuildAccelerationStructuresKHR()(pCmdList->GetImpl()->VKCmdBuffer(), 1, &asInputs, tlasRanges);

        Barrier asBarrier = Barrier::UAV(this->GetBuffer()->GetResource());
        ResourceBarrier(pCmdList, 1, &asBarrier);
        AsBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                  VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        m_Built = true;
    }

    void TLASInternal::AddInstance(const BLAS* pBlas, const Mat4& transform, uint32_t instanceID)
    {
        VkAccelerationStructureInstanceKHR tlasStructure{};
        memcpy((void*)&tlasStructure.transform, math::toFloatPtr(math::transpose(transform)), sizeof(tlasStructure.transform));
        tlasStructure.mask = 0xff;
        tlasStructure.instanceCustomIndex = instanceID;
        tlasStructure.instanceShaderBindingTableRecordOffset = 0;

        tlasStructure.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        tlasStructure.accelerationStructureReference = static_cast<const BLASInternal*>(pBlas)->GetAddress();

        m_VKInstances.push_back(tlasStructure);
    }

    //////////////////////////////////////////////////////////////////////////
    // ASManager

    ASManager* ASManager::CreateASManager()
    {
        return new ASManagerInternal();
    }

    struct ASManagerInternal::MdlasCache
    {
        static constexpr uint64_t PoseRetentionFrames = 8;
        static constexpr uint64_t MiB = 1024 * 1024;
        struct Request
        {
            uint32_t repeat = 0;
            bool resolved = false;
            VkDeviceAddress address = 0;
        };
        using Requests = std::unordered_map<std::string_view, Request>;

        struct Group
        {
            std::vector<Instance> incoming, previous, relative;
            std::vector<const Entity*> sources;
            Instance top{};
            std::string signature;
            Bounds localBounds;
            float minimumDistanceSquared = std::numeric_limits<float>::infinity();
            uint64_t lastPackedFrame = 0;
        };
        struct Entry
        {
            std::unique_ptr<Buffer> result, scratch, input;
            VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
            VkDeviceAddress address = 0;
            uint64_t resultBytes = 0;
            uint64_t allocatedBytes = 0;
            uint64_t lastUse = 0;
            uint32_t count = 0;

            ~Entry()
            {
                if (handle)
                {
                    auto* device = GetDevice()->GetImpl();
                    device->GetDestroyAccelerationStructureKHR()(device->VKDevice(), handle, nullptr);
                }
            }
        };
        struct RetiredEntry
        {
            uint64_t fence;
            std::unique_ptr<Entry> entry;
        };
        std::map<const Entity*, Group> groups;
        std::unordered_map<VkDeviceAddress, Bounds> meshBounds;
        std::vector<Group*> candidates;
        Requests requests;
        std::unordered_map<std::string, std::unique_ptr<Entry>> entries;
        std::vector<RetiredEntry> retired;
        std::atomic<bool> invalidate{false};
        uint64_t frame = 0;
        uint64_t allocated = 0;
        uint64_t budget = 0;
        uint64_t hits = 0, placementHits = 0, misses = 0, recycled = 0, evictions = 0, builds = 0, blocked = 0;
        uint32_t previousPacked = 0;
        bool rebuilt = false;

        void BeginFrame()
        {
            rebuilt = false;
            requests.clear();
            if (!budget)
            {
                LocalVideoMemoryInfo memory{};
                GetDevice()->QueryLocalVideoMemoryInfo(memory);
                budget = std::clamp(memory.Budget / 512, 8 * MiB, 32 * MiB);
            }
            if (retired.empty())
                return;
            const auto completed = GetDevice()->QueryLastCompletedValue(CommandQueue::Graphics);
            for (auto it = retired.begin(); it != retired.end();)
            {
                if (it->fence > completed)
                {
                    ++it;
                    continue;
                }
                allocated -= it->entry->allocatedBytes;
                it = retired.erase(it);
            }
        }

        // All signatures requested this frame are pinned before resolving the first one.
        auto FindIdle(uint32_t count, uint64_t age)
        {
            auto oldest = entries.end();
            for (auto it = entries.begin(); it != entries.end(); ++it)
            {
                const auto& entry = *it->second;
                if ((count && entry.count != count) || frame - entry.lastUse < age || requests.count(it->first))
                    continue;
                if (oldest == entries.end() || entry.lastUse < oldest->second->lastUse ||
                    (entry.lastUse == oldest->second->lastUse && it->first < oldest->first))
                    oldest = it;
            }
            return oldest;
        }

        bool MakeRoom(uint64_t bytes)
        {
            if (bytes > budget)
                return false;
            if (allocated <= budget - bytes)
                return true;

            uint64_t pending = 0;
            for (const auto& item : retired)
                pending += item.entry->allocatedBytes;
            auto* device = GetDevice();
            const auto fence = device->GetImpl()->GetLatestSemaphoreValue(CommandQueue::Graphics);
            const auto completed = device->QueryLastCompletedValue(CommandQueue::Graphics);
            while (allocated - pending > budget - bytes)
            {
                auto oldest = FindIdle(0, 1);
                if (oldest == entries.end())
                    break;
                const auto size = oldest->second->allocatedBytes;
                if (completed >= fence)
                    allocated -= size;
                else
                {
                    retired.push_back({fence, std::move(oldest->second)});
                    pending += size;
                }
                entries.erase(oldest);
                ++evictions;
            }
            return allocated <= budget - bytes;
        }

        VkDeviceAddress GetOrBuild(const std::string& key, const std::vector<Instance>& leaves, CommandList* cmdList,
                                   std::optional<GPUScopedProfileCapture>& buildTimer)
        {
            auto found = entries.find(key);
            if (found != entries.end())
            {
                ++hits;
                found->second->lastUse = frame;
                return found->second->address;
            }
            ++misses;
            const auto count = static_cast<uint32_t>(leaves.size());
            auto slot = FindIdle(count, PoseRetentionFrames);
            VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
            geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
            geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
            VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
            build.type = VK_ACCELERATION_STRUCTURE_TYPE_MID_LEVEL_AMDX;
            build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
            build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
            build.geometryCount = 1;
            build.pGeometries = &geometry;

            auto* device = GetDevice()->GetImpl();
            std::unique_ptr<Entry> entry;
            auto cmd = cmdList->GetImpl()->VKCmdBuffer();
            if (slot != entries.end())
            {
                entry = std::move(slot->second);
                entries.erase(slot);
                // Old frames can still trace this address. Order new transfer/build work after all prior reads.
                AsBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                               VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                              VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                          VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                              VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
                ++recycled;
                ++evictions;
            }
            else
            {
                VkAccelerationStructureBuildSizesInfoKHR size{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
                device->GetAccelerationStructureBuildSizesKHR()(device->VKDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                                                &build, &count, &size);
                const uint64_t bytes = size.accelerationStructureSize + size.buildScratchSize + count * sizeof(Instance);
                if (!MakeRoom(bytes))
                {
                    ++blocked;
                    return 0;
                }
                entry = std::make_unique<Entry>();
                BufferDesc input{};
                input.Type = BufferType::Data;
                input.Size = static_cast<uint32_t>(count * sizeof(Instance));
                input.Name = L"MDLAS child instances";
                entry->input.reset(Buffer::CreateBufferResource(&input, ResourceState::CommonResource));
                entry->result.reset(CreateASBuffer(size.accelerationStructureSize, L"MDLAS result"));
                entry->scratch.reset(CreateScratchBuffer(size.buildScratchSize, L"MDLAS scratch"));
                VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
                create.type = build.type;
                create.buffer = entry->result->GetAddressInfo().GetImpl()->Buffer;
                create.size = size.accelerationStructureSize;
                if (device->GetCreateAccelerationStructureKHR()(device->VKDevice(), &create, nullptr, &entry->handle) != VK_SUCCESS)
                    return 0;
                VkAccelerationStructureDeviceAddressInfoKHR address{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
                address.accelerationStructure = entry->handle;
                entry->address = device->GetGetAccelerationStructureDeviceAddressKHR()(device->VKDevice(), &address);
                if (!entry->address)
                    return 0;
                entry->count = count;
                entry->resultBytes = size.accelerationStructureSize;
                entry->allocatedBytes = bytes;
                allocated += bytes;
            }

            // One timestamp pair for this batch, including large streaming arrivals.
            if (!buildTimer)
                buildTimer.emplace(cmdList, L"MDLAS::Build");
            geometry = InstanceGeometry(entry->input.get());
            build.dstAccelerationStructure = entry->handle;
            build.scratchData.deviceAddress = entry->scratch->GetResource()->GetImpl()->GetDeviceAddress();
            UploadInstances(cmd, entry->input.get(), leaves);
            VkAccelerationStructureBuildRangeInfoKHR range{};
            range.primitiveCount = count;
            const VkAccelerationStructureBuildRangeInfoKHR* ranges[] = {&range};
            device->GetCmdBuildAccelerationStructuresKHR()(cmd, 1, &build, ranges);
            AsBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                      VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
            entry->lastUse = frame;
            ++builds;
            rebuilt = true;
            return entries.emplace(key, std::move(entry)).first->second->address;
        }
    };

    ASManagerInternal::ASManagerInternal() :
        ASManager()
    {
        m_ClassicTlas.reset(TLAS::CreateTLAS());
        m_pTlas = m_ClassicTlas.get();
        m_Mdlas = std::make_unique<MdlasCache>();
    }

    ASManagerInternal::~ASManagerInternal()
    {
        m_pTlas = nullptr;
    }

    void ASManagerInternal::InvalidateGroupingCache()
    {
        m_Mdlas->invalidate.store(true);
    }

    void ASManagerInternal::Update(cauldron::CommandList* pCmdList)
    {
        CPUScopedProfileCapture layoutMarker(L"RT layout selection and submission");
        const auto& mode = GetConfig()->RayTracingLayout;
        const bool adaptive = mode == "adaptive";
        const bool hybridRefit = mode == "hybrid-refit";
        const bool native = mode == "native" || (mode == "switch" && (m_Mdlas->frame / 90) % 2);
        const bool selectGroups = (native || adaptive || hybridRefit) && GetDevice()->GetImpl()->SupportsMdlas();
        if (mode == "switch")
        {
            if (selectGroups && !m_SwitchPackedTlas)
                m_SwitchPackedTlas.reset(TLAS::CreateTLAS());
            TLAS* next = selectGroups ? m_SwitchPackedTlas.get() : m_ClassicTlas.get();
            if (m_pTlas != next)
            {
                // Keep both backing stores resident. The experimental driver is exercised at a drained frame boundary.
                GetDevice()->FlushAllCommandQueues();
                m_pTlas = next;
            }
        }
        auto* tlas = static_cast<TLASInternal*>(m_pTlas);
        if (m_Mdlas->invalidate.exchange(false))
        {
            GetDevice()->FlushAllCommandQueues();
            m_Mdlas->entries.clear();
            m_Mdlas->requests.clear();
            m_Mdlas->groups.clear();
            m_Mdlas->meshBounds.clear();
            m_Mdlas->retired.clear();
            m_Mdlas->allocated = 0;
            static_cast<TLASInternal*>(m_ClassicTlas.get())->RequireRebuild();
            if (m_SwitchPackedTlas)
                static_cast<TLASInternal*>(m_SwitchPackedTlas.get())->RequireRebuild();
        }
        tlas->Reset();
        if (selectGroups)
        {
            m_Mdlas->BeginFrame();
            for (auto& pair : m_Mdlas->groups)
            {
                pair.second.incoming.clear();
                pair.second.sources.clear();
            }
        }
        uint32_t leafCount = 0;

        while (!m_ManagedInstances.empty())
        {
            ASInstance& asInstance = m_ManagedInstances.front();

            const BLAS* activeBlas = asInstance.Mesh->HasAnimatedBlas() ? asInstance.AnimatedBlas : asInstance.Mesh->GetStaticBlas();
            const uint32_t id = asInstance.Mesh->GetRayHitMeshIndex();
            if (asInstance.AnimatedBlas)
                tlas->RequireRebuild();
            if (activeBlas && activeBlas->GetBuffer())
            {
                const auto address = static_cast<const BLASInternal*>(activeBlas)->GetAddress();
                auto instance = MakeInstance(asInstance.Transform, address, id);
                if (selectGroups && asInstance.Group && !asInstance.AnimatedBlas)
                {
                    auto& group = m_Mdlas->groups[asInstance.Group];
                    group.incoming.push_back(instance);
                    group.sources.push_back(asInstance.Source);
                    auto& meshBounds = m_Mdlas->meshBounds;
                    if (hybridRefit && meshBounds.find(address) == meshBounds.end())
                        meshBounds.emplace(address, MeshBounds(*asInstance.Mesh));
                }
                else
                    tlas->AddInstance(instance);
                ++leafCount;
            }

            m_ManagedInstances.pop();
        }

        auto& candidates = m_Mdlas->candidates;
        candidates.clear();
        auto& requests = m_Mdlas->requests;
        for (auto& pair : m_Mdlas->groups)
        {
            auto& group = pair.second;
            auto& flat = group.incoming;
            if (!selectGroups || flat.empty())
                continue;
            const Instance top = MakeInstance(pair.first->GetTransform(), 0, 0);
            if (!group.signature.empty() && group.previous.size() == flat.size() &&
                memcmp(group.previous.data(), flat.data(), flat.size() * sizeof(Instance)) == 0 &&
                memcmp(&group.top.transform, &top.transform, sizeof(top.transform)) == 0)
            {
                ++requests[group.signature].repeat;
                candidates.push_back(&group);
                continue;
            }
            group.signature.clear();
            bool translationOnly = flat.size() >= 2 && flat.size() <= 64;
            for (size_t row = 0; row < 3; ++row)
                for (size_t col = 0; col < 3; ++col)
                    translationOnly &= top.transform.matrix[row][col] == (row == col ? 1.f : 0.f);
            if (!translationOnly)
            {
                for (const auto& leaf : flat) tlas->AddInstance(leaf);
                continue;
            }
            auto& relative = group.relative;
            relative = flat;
            for (size_t i = 0; i < relative.size(); ++i)
            {
                auto& leaf = relative[i];
                if (const auto* source = group.sources[i])
                {
                    const auto* manager = AnimationComponentMgr::Get();
                    auto* animation = manager ? source->GetComponent<AnimationComponent>(manager) : nullptr;
                    const Mat4 localMatrix = animation ? animation->GetLocalTransform() : source->GetRtLocalTransform();
                    const auto world = MakeInstance(pair.first->GetTransform() * localMatrix, 0, 0);
                    if (memcmp(&world.transform, &leaf.transform, sizeof(leaf.transform)) == 0)
                    {
                        leaf.transform = MakeInstance(localMatrix, 0, 0).transform;
                        continue;
                    }
                }
                for (size_t row = 0; row < 3; ++row)
                {
                    float& translation = leaf.transform.matrix[row][3];
                    float world = translation;
                    translation -= top.transform.matrix[row][3];
                    translationOnly &= translation + top.transform.matrix[row][3] == world;
                }
            }
            if (!translationOnly)
            {
                for (const auto& leaf : flat) tlas->AddInstance(leaf);
                continue;
            }
            if (hybridRefit)
            {
                group.localBounds = {};
                float childArea = 0;
                for (const auto& leaf : relative)
                {
                    const auto child = m_Mdlas->meshBounds.at(leaf.accelerationStructureReference).Transform(leaf.transform);
                    group.localBounds.Include(child);
                    childArea += child.ProjectedArea();
                }
                const float area = group.localBounds.ProjectedArea();
                const float savedLeaves = static_cast<float>(relative.size() - 1);
                group.minimumDistanceSquared =
                    std::isfinite(area) && area > 0 && area <= 1.75f * childArea
                        ? 96.f * area / savedLeaves
                        : std::numeric_limits<float>::infinity();
            }
            std::sort(relative.begin(), relative.end(), [](const Instance& a, const Instance& b) {
                return memcmp(&a, &b, sizeof(Instance)) < 0;
            });
            group.signature.assign(reinterpret_cast<const char*>(relative.data()), relative.size() * sizeof(Instance));
            group.top = top;
            group.previous = flat;
            ++requests[group.signature].repeat;
            candidates.push_back(&group);
        }
        std::optional<GPUScopedProfileCapture> buildTimer;
        uint32_t packed = 0;
        uint32_t packedLeaves = 0;
        const auto camera = GetScene()->GetSceneInfo().CameraInfo.CameraPos;
        for (auto* candidate : candidates)
        {
            auto top = candidate->top;
            const auto& transform = top.transform.matrix;
            const float dx = transform[0][3] - camera.getX();
            const float dz = transform[2][3] - camera.getZ();
            auto& request = requests.at(candidate->signature);
            const auto repetition = request.repeat;
            bool eligible = native || (adaptive && repetition >= 4 && candidate->relative.size() >= 3 &&
                                       (repetition >= 32 || dx * dx + dz * dz >= 24.f * 24.f));
            if (hybridRefit && repetition >= 8 && candidate->relative.size() >= 3 &&
                std::isfinite(candidate->minimumDistanceSquared))
            {
                const std::array<float, 3> eye{camera.getX(), camera.getY(), camera.getZ()};
                float distanceSquared = 0;
                for (size_t axis = 0; axis < eye.size(); ++axis)
                {
                    const float localEye = eye[axis] - transform[axis][3];
                    const float outside = (std::max)({candidate->localBounds.lower[axis] - localEye, 0.f,
                                                      localEye - candidate->localBounds.upper[axis]});
                    distanceSquared += outside * outside;
                }
                // A successfully packed group uses the exit threshold on the next frame.
                const bool wasPacked = m_Mdlas->frame > 0 && candidate->lastPackedFrame == m_Mdlas->frame;
                const float minimumDistance = 92.f * (wasPacked ? 0.8f : 1.f);
                eligible = distanceSquared >= (std::max)(minimumDistance * minimumDistance,
                                                          candidate->minimumDistanceSquared);
            }
            if (eligible && !request.resolved)
            {
                request.resolved = true;
                request.address = m_Mdlas->GetOrBuild(candidate->signature, candidate->relative, pCmdList, buildTimer);
            }
            else if (eligible && request.address)
                ++m_Mdlas->placementHits;

            if (eligible && request.address)
            {
                top.accelerationStructureReference = request.address;
                top.flags = 0;
                tlas->AddInstance(top);
                if (hybridRefit)
                    candidate->lastPackedFrame = m_Mdlas->frame + 1;
                ++packed;
                packedLeaves += static_cast<uint32_t>(candidate->relative.size());
            }
            else
            {
                for (const auto& leaf : candidate->incoming)
                    tlas->AddInstance(leaf);
            }
        }
        buildTimer.reset();
        const bool changed = (m_Mdlas->previousPacked == 0) != (packed == 0);
        ++m_Mdlas->frame;
        if (m_Mdlas->frame % 90 == 0 || changed)
        {
            uint64_t mdlasBytes = 0;
            for (const auto& entry : m_Mdlas->entries)
                mdlasBytes += entry.second->resultBytes;
            if (selectGroups)
                CAUDRON_LOG_INFO(L"MDLAS cache frame=%llu requested=%zu hits=%llu placement_hits=%llu misses=%llu builds=%llu recycled=%llu evictions=%llu blocked=%llu allocated_bytes=%llu budget_bytes=%llu retired=%zu packed_leaves=%u",
                                m_Mdlas->frame, requests.size(), m_Mdlas->hits, m_Mdlas->placementHits, m_Mdlas->misses, m_Mdlas->builds,
                                m_Mdlas->recycled, m_Mdlas->evictions, m_Mdlas->blocked, m_Mdlas->allocated,
                                m_Mdlas->budget, m_Mdlas->retired.size(), packedLeaves);
            CAUDRON_LOG_INFO(L"RT layout=%S frame=%llu BLAS leaves=%u TLAS instances=%u MDLAS instances=%u cached=%zu MDLAS_result_bytes=%llu TLAS_reserved_bytes=%llu",
                            mode.c_str(), m_Mdlas->frame, leafCount, leafCount - packedLeaves + packed,
                            packed, m_Mdlas->entries.size(), mdlasBytes, tlas->ResultBytes());
        }
        m_Mdlas->previousPacked = packed;
        // A recycled address can retain the same TLAS instance bytes while its bounds change.
        if (selectGroups && m_Mdlas->rebuilt)
            tlas->RequireRebuild();
        if (changed)
        {
            GPUScopedProfileCapture transition(pCmdList, L"RT layout transition");
            tlas->Build(pCmdList);
        }
        else
            tlas->Build(pCmdList);
    }

} // namespace cauldron

#endif // #if defined(_VK)
