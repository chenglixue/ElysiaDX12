#pragma once
#include <cstdint>
#include <vector>
#include "IShadowTechnique.h"
#include "Runtime/Core/public/BufferUtility.h"

namespace ElysiaRenderer
{
    class DX12Light;

    class VSMShadowTechnique : public IShadowTechnique
    {
    public:
        struct alignas(16) VSMCascadeData
        {
            Matrix LightViewProj; // World -> Light Clip (Standard-Z: near 0.0, far 1.0)
            Vector4 WorldCenterAndRadius; // xyz = snapped world center, w = flip radius R_c (ortho half-extent = 2 * R_c)
            Vector4 PageOffsetAndBias;
            // xy = D3D12 integer page delta from previous frame (newVPage - oldVPage), z = texel world width, w = zHalfRange
        };
        static_assert(sizeof(VSMCascadeData) == 96, "VSMCascadeData must match VSMCommon.hlsli layout");

        VSMShadowTechnique() = default;
        virtual ~VSMShadowTechnique() override;

        virtual ShadowMethod GetMethod() const override
        {
            return ShadowMethod::VirtualShadowMap;
        }

        virtual const char* GetName() const override
        {
            return "VirtualShadowMap";
        }

        virtual void Activate(ElysiaCore::DX12Device* pDevice) override;
        virtual void Deactivate() override;
        virtual void OnSettingsChanged() override;
        virtual void UpdatePipeline() override;
        virtual void Execute(ShadowEvalContext& ctx) override;

        virtual RenderTexture* GetDebugShadowMapRT() const override
        {
            return nullptr;
        }

        UINT GetClipmapCount() const noexcept
        {
            return m_clipmapCount;
        }

        UINT GetDimPages() const noexcept
        {
            return m_dimPages;
        }

        UINT GetVirtualResolution() const noexcept
        {
            return m_dimPages * kVSMPageSize;
        }

        UINT GetPhysicalPoolPagesPerAxis() const noexcept
        {
            return m_physPoolPagesX;
        }

        UINT GetMaxPhysicalPages() const noexcept
        {
            return m_maxPhysPages;
        }

        RenderTexture* GetPageTableRT() const noexcept
        {
            return m_pPageTableRT;
        }

        RenderTexture* GetPageRequestRT() const noexcept
        {
            return m_pPageRequestRT;
        }

        RenderTexture* GetPhysicalPoolRT() const noexcept
        {
            return m_pPhysicalPoolRT;
        }

        ElysiaCore::BufferHandle GetCascadeBuffer() const noexcept
        {
            return m_pCascadeBuffer;
        }

        ElysiaCore::BufferHandle GetAllocCounterBuffer() const noexcept
        {
            return m_pAllocCounterBuffer;
        }

    private:
        struct Int64Point
        {
            int64_t x = 0;
            int64_t y = 0;
        };

        static constexpr const wchar_t* kPageTableRTName = L"VSM Page Table RT";
        static constexpr const wchar_t* kPageRequestRTName = L"VSM Page Request RT";
        static constexpr const wchar_t* kPhysicalPoolRTName = L"VSM Physical Pool RT";

        ElysiaCore::DX12Device* m_pDevice = nullptr;

        UINT m_clipmapCount = 4u;
        UINT m_dimPages = 32u;
        UINT m_physPoolPagesX = 16u;
        UINT m_maxPhysPages = 256u;

        // Per-clipmap virtual page table [dimPages x (dimPages * clipmapCount)], DXGI_FORMAT_R32_UINT.
        RenderTexture* m_pPageTableRT = nullptr;
        // Per-frame page request flags [dimPages x (dimPages * clipmapCount)], DXGI_FORMAT_R32_UINT.
        RenderTexture* m_pPageRequestRT = nullptr;
        // Physical depth page pool [(physPoolPagesX * 128) x (physPoolPagesX * 128)], DXGI_FORMAT_R32_UINT.
        RenderTexture* m_pPhysicalPoolRT = nullptr;

        // StructuredBuffer<VSMCascadeData> uploaded per frame on CPU.
        ElysiaCore::BufferHandle m_pCascadeBuffer;
        // Single-uint atomic allocation counter for AllocatePagesCS / ClearPhysicalPagesCS.
        ElysiaCore::BufferHandle m_pAllocCounterBuffer;

        std::vector<VSMCascadeData> m_cascades;
        std::vector<Int64Point> m_prevSnapCoords;
        bool m_bHasPrevSnap = false;
        Vector3 m_lightUp = Vector3::UnitY;

        void AllocateResources();
        void ReleaseResources();
        void UpdateClipmaps(const DX12Camera& camera, const DX12Light& mainLight);
    };
}