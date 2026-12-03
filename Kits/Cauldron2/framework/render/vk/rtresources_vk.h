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

#pragma once

#if defined(_VK)

#include "../rtresources.h"

#include <vulkan/vulkan.h>
#include <memory>
#include <string_view>

namespace cauldron
{

    inline bool LayoutMayTraceMdlas(std::string_view layout)
    {
        return layout == "native" || layout == "adaptive" || layout == "hybrid-refit" || layout == "switch";
    }

    class Mesh;
    class Buffer;

    class BLASInternal final : public BLAS
    {
    public:
        void Build(cauldron::CommandList* pCmdList) override;
        void InitBufferResources() override;
        void AddGeometry(const Mesh* pMesh, const std::vector<VertexBufferInformation>& vertexPositions) override;
        VkDeviceAddress GetAddress() const { return m_Address; }

    private:
        friend class BLAS;
        BLASInternal() : BLAS() {};
        virtual ~BLASInternal();

    private:

        std::vector<VkAccelerationStructureGeometryKHR>       m_VKRTGeometries      = {};
        std::vector<uint32_t>                                 m_VKRTMaxPrimitives   = {};
        std::vector<VkAccelerationStructureBuildRangeInfoKHR> m_VKRTBuildRangeInfos = {};

        VkAccelerationStructureBuildGeometryInfoKHR           m_VKRTAccelStructInputs = {};
        VkAccelerationStructureKHR                            m_VKBLAS                = VK_NULL_HANDLE;
        VkDeviceAddress                                       m_Address               = 0;
        bool                                                  m_AllowRefit            = false;
        uint32_t                                              m_BuildCount            = 0;
    };

    class TLASInternal final : public TLAS
    {
    public:
        void Reset() { m_VKInstances.clear(); };
        void Build(cauldron::CommandList* pCmdList)            override;
        void AddInstance(const BLAS* pBlas, const Mat4& transform, const uint32_t instanceID) override;
        void AddInstance(VkAccelerationStructureInstanceKHR instance) { m_VKInstances.push_back(instance); }
        void RequireRebuild() { m_ForceRebuild = true; }
        const VkAccelerationStructureKHR& GetHandle() const { return m_VKTLAS; };
        bool IsBuilt() const { return m_Built; }
        uint64_t ResultBytes() const { return m_ResultBytes; }

    private:
        friend class TLAS;
        TLASInternal();
        virtual ~TLASInternal();
        void Reserve(uint32_t count);

    private:
        std::vector<VkAccelerationStructureInstanceKHR> m_VKInstances     = {};
        std::vector<VkAccelerationStructureInstanceKHR> m_PreviousInstances;
        VkAccelerationStructureKHR                      m_VKTLAS          = VK_NULL_HANDLE;
        Buffer*                                         m_pInstanceBuffer = nullptr;
        bool                                            m_Built = false;
        bool                                            m_ForceRebuild = false;
        uint32_t                                        m_Capacity = 0;
        uint64_t                                        m_ResultBytes = 0;
        const VkBuildAccelerationStructureFlagsKHR      m_BuildFlags;
    };

    class ASManagerInternal final : public ASManager
    {
    public:
        void Update(cauldron::CommandList* pCmdList) override;
        void InvalidateGroupingCache() override;

    private:
        friend class ASManager;
        ASManagerInternal();
        virtual ~ASManagerInternal();
        struct MdlasCache;
        std::unique_ptr<MdlasCache> m_Mdlas;
        std::unique_ptr<TLAS> m_ClassicTlas;
        std::unique_ptr<TLAS> m_SwitchPackedTlas;

    };

} // namespace cauldron

#endif // #if defined(_VK)
