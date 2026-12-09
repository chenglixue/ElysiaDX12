#pragma once
#include <vector>

#include "BasePass.h"
#include "IShadowTechnique.h"
#include "Runtime/Core/public/BufferUtility.h"
#include "Runtime/RenderCore/public/RenderResource.h"
#include "Runtime/RenderCore/public/VSM/FVirtualShadowMap.h"
#include "Runtime/RenderCore/public/VSM/VirtualShadowMapClipmap.h"

namespace ElysiaRenderer
{
    class DX12Light;

    class VSMShadowTechnique : public IShadowTechnique
    {
    public:
        using VSMCascadeData = ElysiaRenderer::VSMCascadeData;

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

        int GetFirstLevel() const noexcept
        {
            return m_virtualShadowMap.FirstLevel;
        }

        int GetLastLevel() const noexcept
        {
            return m_virtualShadowMap.GetLastLevel();
        }

        UINT GetClipmapCount() const noexcept
        {
            return m_virtualShadowMap.ClipmapCount;
        }

        UINT GetDimPages() const noexcept
        {
            return m_virtualShadowMap.DimPages;
        }

        UINT GetVirtualResolution() const noexcept
        {
            return m_virtualShadowMap.GetVirtualResolution();
        }

        UINT GetPhysicalPoolPagesPerAxis() const noexcept
        {
            return m_virtualShadowMap.PhysPoolPagesPerAxis;
        }

        UINT GetMaxPhysicalPages() const noexcept
        {
            return m_virtualShadowMap.MaxPhysicalPages;
        }

        const FVirtualShadowMap& GetVirtualShadowMap() const noexcept
        {
            return m_virtualShadowMap;
        }

        const FVirtualShadowMapClipmap& GetClipmap() const noexcept
        {
            return m_clipmap;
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
#define VSM_PASS_LIST(X) \
        X(CLEAR_TABLE_PASS,         "public\\VSM\\ClearTable.hlsl",               true,  ClearTablesCS)
        DECLARE_SHADER_PASSES(VSM_PASS_LIST, VSM_PASS_COUNT);
#undef VSM_PASS_LIST
        struct ShaderIDs
        {
            static inline const size_t g_ClipmapCount = PropertyToID(L"g_ClipmapCount");
            static inline const size_t g_DimPages = PropertyToID(L"g_DimPages");
            static inline const size_t g_PageRequestUAV = PropertyToID(L"g_PageRequestUAV");
            static inline const size_t g_PageTableUAV = PropertyToID(L"g_PageTableUAV");
            static inline const size_t g_AllocCounterUAV = PropertyToID(L"g_AllocCounterUAV");
        };

        static constexpr const wchar_t* kPageTableRTName = L"VSM Page Table RT";
        static constexpr const wchar_t* kPageRequestRTName = L"VSM Page Request RT";
        static constexpr const wchar_t* kPhysicalPoolRTName = L"VSM Physical Pool RT";

        ElysiaCore::DX12Device* m_pDevice = nullptr;

        std::unique_ptr<Material> m_pMaterial = nullptr;

        FVirtualShadowMap m_virtualShadowMap{};
        FVirtualShadowMapClipmap m_clipmap{};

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

        void AllocateResources();
        void ReleaseResources();

        void UpdateClipmaps(const DX12Camera& camera, const DX12Light& mainLight);

        void ClearTable(ShadowEvalContext& ctx);
    };
}