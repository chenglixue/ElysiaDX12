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

        VSMShadowTechnique();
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

        RenderTexture* GetDebugVisualizeRT() const override;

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
        X(CLEAR_TABLE_PASS,         "public\\VSM\\ClearTable.hlsl",               true,  ClearTablesCS) \
        X(MARK_PAGE_PASS,           "public\\VSM\\MarkPage.hlsl",                 true,  MarkPageCS) \
        X(ALLOCATE_PAGE_PASS,       "public\\VSM\\AllocatePage.hlsl",             true,  AllocatePagesCS) \
        X(CLEAR_PHYSICAL_PAGES_PASS,"public\\VSM\\ClearPhysicalPages.hlsl",       true,  ClearPhysicalPagesCS) \
        X(DEPTH_WRITE_PASS,         "public\\VSM\\VSMDepthWrite.hlsl",            false, VS) \
        X(PROJECT_SHADOW_PASS,      "public\\VSM\\ProjectShadow.hlsl",            true,  ProjectShadowCS) \
        X(VISUALIZE_PASS,           "public\\VSM\\VSMVisualize.hlsl",             true,  VSMVisualizeCS)
        DECLARE_SHADER_PASSES(VSM_PASS_LIST, VSM_PASS_COUNT);
#undef VSM_PASS_LIST
        struct ShaderIDs
        {
            static inline const size_t g_ClipmapCount = PropertyToID(L"g_ClipmapCount");
            static inline const size_t g_ClipmapIndex = PropertyToID(L"g_ClipmapIndex");
            static inline const size_t g_DimPages = PropertyToID(L"g_DimPages");
            static inline const size_t g_PhysPoolPagesX = PropertyToID(L"g_PhysPoolPagesX");
            static inline const size_t g_MaxPhysPages = PropertyToID(L"g_MaxPhysPages");
            static inline const size_t g_PageRequestUAV = PropertyToID(L"g_PageRequestUAV");
            static inline const size_t g_PageTableUAV = PropertyToID(L"g_PageTableUAV");
            static inline const size_t g_AllocCounterUAV = PropertyToID(L"g_AllocCounterUAV");
            static inline const size_t g_CurrJitterViewProjInv = PropertyToID(L"g_CurrJitterViewProjInv");
            static inline const size_t g_ScreenSize = PropertyToID(L"g_ScreenSize");
            static inline const size_t g_FirstLevel = PropertyToID(L"g_FirstLevel");
            static inline const size_t g_ResolutionLodBias = PropertyToID(L"g_ResolutionLodBias");
            static inline const size_t g_NormalBiasTexels = PropertyToID(L"g_NormalBiasTexels");
            static inline const size_t g_CascadeBufferSRV = PropertyToID(L"g_CascadeBufferSRV");
            static inline const size_t g_VisualizeMode = PropertyToID(L"g_VisualizeMode");
            static inline const size_t g_PageRequestSRV = PropertyToID(L"g_PageRequestSRV");
            static inline const size_t g_PageTableSRV = PropertyToID(L"g_PageTableSRV");
            static inline const size_t g_AllocCounterSRV = PropertyToID(L"g_AllocCounterSRV");
            static inline const size_t g_PhysicalPoolUAV = PropertyToID(L"g_PhysicalPoolUAV");
            static inline const size_t g_PhysicalPoolSRV = PropertyToID(L"g_PhysicalPoolSRV");
            static inline const size_t g_ShadowMaskUAV = PropertyToID(L"g_ShadowMaskUAV");
            static inline const size_t g_OutputUAV = PropertyToID(L"g_OutputUAV");
        };

        static constexpr UINT Max_RenderItem_Count = 8192;

        struct alignas(16) MeshData
        {
            Matrix world_M;

            float opacity;
            float cutoff;
            UINT baseColorTexIndex;
            UINT vertexOffset;

            UINT indexOffset;
            ElysiaHelper::UINT3 pad;
        };

        struct alignas(16) IndirectCommand
        {
            struct
            {
                UINT meshDataBufferIndex;
                UINT meshDataIndex;
            } pushConstants;

            D3D12_VERTEX_BUFFER_VIEW vertexBufferView;
            D3D12_INDEX_BUFFER_VIEW indexBufferView;
            D3D12_DRAW_INDEXED_ARGUMENTS drawArguments;
        };

        static_assert(offsetof(IndirectCommand, vertexBufferView) == 8);
        static_assert(offsetof(IndirectCommand, indexBufferView) == 24);
        static_assert(offsetof(IndirectCommand, drawArguments) == 40);

        static constexpr const wchar_t* kPageTableRTName = L"VSM Page Table RT";
        static constexpr const wchar_t* kPageRequestRTName = L"VSM Page Request RT";
        static constexpr const wchar_t* kPhysicalPoolRTName = L"VSM Physical Pool RT";
        static constexpr const wchar_t* kVisualizeRTName = L"VSM Visualize RT";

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
        RenderTexture* m_pVisualizeRT = nullptr;
        UINT m_visualizeWidth = 0;
        UINT m_visualizeHeight = 0;

        // StructuredBuffer<VSMCascadeData> uploaded per frame on CPU.
        BufferHandle m_pCascadeBuffer;
        std::array<BufferHandle, NUM_FRAMES_IN_FLIGHT> m_cascadeBuffers;
        // Single-uint atomic allocation counter for AllocatePagesCS / ClearPhysicalPagesCS.
        BufferHandle m_pAllocCounterBuffer;

        std::vector<VSMCascadeData> m_cascades;

        std::vector<MeshData> m_meshDatas;
        std::vector<IndirectCommand> m_indirectCommands;
        BufferHandle m_pMeshDataBuffer;
        BufferHandle m_pIndirectDataBuffer;
        ComPtr<ID3D12CommandSignature> m_pCommandSignature;

        uint64_t m_cachedTopologyVersion = 0;
        uint64_t m_cachedTransformVersion = 0;
        uint64_t m_cachedMaterialVersion = 0;
        UINT m_cachedItemCount = 0;
        UINT m_cachedCommandCount = 0;
        UINT m_cachedMeshDataHeapIndex = UINT_MAX;

        void AllocateResources();
        void ReleaseResources();
        void ReleaseVisualizeRT();

        void UpdateClipmaps(const DX12Camera& camera, const DX12Light& mainLight);
        void UploadSceneData(const std::vector<RenderItem>& renderItems);

        void ClearTable(ShadowEvalContext& ctx);
        void MarkPage(ShadowEvalContext& ctx);
        void AllocatePage(ShadowEvalContext& ctx);
        void ClearPhysicalPages(ShadowEvalContext& ctx);
        void DepthWrite(ShadowEvalContext& ctx);
        void ProjectShadow(ShadowEvalContext& ctx);
        void Visualize(ShadowEvalContext& ctx);
    };
}