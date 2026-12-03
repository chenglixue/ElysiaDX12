#pragma once
#include "IShadowTechnique.h"
#include "Runtime/Core/public/BufferUtility.h"
#include "Runtime/RenderCore/public/RenderResource.h"

namespace ElysiaRenderer
{
    class ClassicShadowTechnique : public IShadowTechnique
    {
    public:
        ClassicShadowTechnique();
        virtual ~ClassicShadowTechnique() override;

        virtual ShadowMethod GetMethod() const override { return ShadowMethod::ClassicShadowMap; }
        virtual const char* GetName() const override { return "ClassicShadowMap"; }

        virtual void Activate(ElysiaCore::DX12Device* pDevice) override;
        virtual void Deactivate() override;
        virtual void OnSettingsChanged() override;
        virtual void UpdatePipeline() override;
        virtual void Execute(ShadowEvalContext& ctx) override;
        virtual RenderTexture* GetDebugShadowMapRT() const override;

    private:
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

        struct DepthShaderIDs
        {
            static inline size_t shadowNearZ = PropertyToID(L"shadowNearZ");
            static inline size_t shadowFarZ = PropertyToID(L"shadowFarZ");
            static inline size_t shadowDepthBias = PropertyToID(L"shadowDepthBias");
            static inline size_t shadowSlopeDepthBias = PropertyToID(L"shadowSlopeDepthBias");
            static inline size_t shadowMaxSlopeDepthBias = PropertyToID(L"shadowMaxSlopeDepthBias");
            static inline size_t g_sobolSequence = PropertyToID(L"g_sobolSequence");
        };

        struct ProjectionShaderIDs
        {
            static inline size_t viewMatrix = PropertyToID(L"viewMatrix");
            static inline size_t viewMatrix_I = PropertyToID(L"viewMatrix_I");
            static inline size_t projMatrix = PropertyToID(L"projMatrix");
            static inline size_t projMatrix_I = PropertyToID(L"projMatrix_I");
            static inline size_t viewProjMatrix = PropertyToID(L"viewProjMatrix");
            static inline size_t viewProjMatrix_I = PropertyToID(L"viewProjMatrix_I");
            static inline size_t g_ShadowMaskTexIndex = PropertyToID(L"g_ShadowMaskTexIndex");
            static inline size_t g_SobolNoiseTexIndex = PropertyToID(L"g_SobolNoiseTexIndex");
            static inline size_t g_ShadowMaskTexSize = PropertyToID(L"g_ShadowMaskTexSize");
            static inline size_t g_SobolSequence = PropertyToID(L"g_SobolSequence");
            static inline size_t g_ScatterRadius = PropertyToID(L"g_ScatterRadius");
        };

        ElysiaCore::DX12Device* m_pDevice = nullptr;

        std::unique_ptr<Material> m_pDepthMaterial = nullptr;
        std::unique_ptr<Material> m_pProjectionMaterial = nullptr;
        int m_shadowCastPassID = -1;
        int m_shadowProjectionPassID = 0;

        std::vector<Vector2> m_sobolSequences;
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

        std::vector<std::wstring> BuildActiveKeywords() const;
        void UploadSceneData(const std::vector<RenderItem>& renderItems);
        void DrawShadowMap(ShadowEvalContext& ctx);
        void ProjectShadowMask(ShadowEvalContext& ctx);
    };
}
