#pragma once
#include "BasePass.h"
#include "Runtime/RenderCore/public/RenderResource.h"
#include <array>

namespace ElysiaCore
{
    class DX12TextureResource;
}

namespace ElysiaRenderer
{
    class GBufferPass : public BasePass
    {
    public:
        struct RenderTextureIDs
        {
            static inline size_t GBuffer0ID = PropertyToID(L"GBuffer0");
            static inline size_t GBuffer1ID = PropertyToID(L"GBuffer1");
            static inline size_t GBuffer2ID = PropertyToID(L"GBuffer2");
            static inline size_t GBuffer3ID = PropertyToID(L"GBuffer3");
            static inline size_t GBuffer4ID = PropertyToID(L"GBuffer4");
            static inline size_t GBuffer5ID = PropertyToID(L"GBuffer5");
            static inline size_t GBuffer6ID = PropertyToID(L"GBuffer6");
            static inline size_t GBufferHIZID = PropertyToID(L"GBuffer HIZ RT");
        };

        struct TAAData
        {
            static inline Matrix Pre_View_M;
            static inline Matrix Pre_Proj_M;
            static inline Matrix Pre_ViewProj_M;
            static inline Matrix Pre_View_I_M;
            static inline Matrix Pre_Proj_I_M;
            static inline Matrix Pre_ViewProj_I_M;
            static inline Matrix Curr_Jitter_ViewProj_I = Matrix::Identity;
        };

        static inline Vector2 m_currJitterUV, m_preJitterUV;
        static inline int m_renderCount = 0;

        GBufferPass();
        virtual ~GBufferPass() override;

        virtual void Configure() override;
        virtual void Render(ElysiaEngine::FrameContext& context) override;
        virtual void UpdatePipeline() override;
        virtual void Dispose() override;

    private:
#define GBUFFER_PASS_LIST(X) \
        X(DRAW_GBUFFER_PASS,           "public\\GBuffer.hlsl",           false, PS) \
        X(CS_GBuffer_COPY_DEPTH,       "public\\CS_GBufferHIZ.hlsl",     true,  GBuffer_Copy_Depth) \
        X(CS_GBuffer_HIZ,              "public\\CS_GBufferHIZ.hlsl",     true,  GBuffer_HIZ) \
        X(CS_CLEAR_COUNTER_BUFFER,     "public\\CS_GBufferCulling.hlsl", true,  ClearCounterBuffer) \
        X(CS_GBUFFER_CULLING_PASS1,    "public\\CS_GBufferCulling.hlsl", true,  GBuffer_Culling_Pass1) \
        X(CS_PREPARE_PASS2_ARGS,       "public\\CS_GBufferCulling.hlsl", true,  PreparePass2DispatchArgs) \
        X(CS_GBUFFER_CULLING_PASS2,    "public\\CS_GBufferCulling.hlsl", true,  GBuffer_Culling_Pass2)
        DECLARE_SHADER_PASSES(GBUFFER_PASS_LIST, GBUFFER_PASS_COUNT);
#undef GBUFFER_PASS_LIST

        static constexpr UINT Max_RenderItem_Count = 8192;
        static constexpr UINT Cull_Group_Size = 64;
        static constexpr UINT Counter_Readback_Slots = 3;

        int m_HIZMipmapCount = 1;

        struct ShaderIDs
        {
            static inline size_t screenSize = PropertyToID(L"screenSize");
            static inline size_t viewMatrix = PropertyToID(L"viewMatrix");
            static inline size_t viewMatrix_I = PropertyToID(L"viewMatrix_I");
            static inline size_t projMatrix = PropertyToID(L"projMatrix");
            static inline size_t projMatrix_I = PropertyToID(L"projMatrix_I");
            static inline size_t viewProjMatrix = PropertyToID(L"viewProjMatrix");
            static inline size_t viewProjMatrix_I = PropertyToID(L"viewProjMatrix_I");
            static inline size_t jitterProjMatrix = PropertyToID(L"jitterProjMatrix");
            static inline size_t jitterProjMatrix_I = PropertyToID(L"jitterProjMatrix_I");
            static inline size_t pre_viewMatrix = PropertyToID(L"pre_viewMatrix");
            static inline size_t pre_viewMatrix_I = PropertyToID(L"pre_viewMatrix_I");
            static inline size_t pre_projMatrix = PropertyToID(L"pre_projMatrix");
            static inline size_t pre_projMatrix_I = PropertyToID(L"pre_projMatrix_I");
            static inline size_t pre_viewProjMatrix = PropertyToID(L"pre_viewProjMatrix");
            static inline size_t pre_viewProjMatrix_I = PropertyToID(L"pre_viewProjMatrix_I");
            static inline size_t preViewProjMatrix = PropertyToID(L"preViewProjMatrix");

            static inline size_t g_AmbientIntensity = PropertyToID(L"g_AmbientIntensity");
            static inline size_t g_AmbientTint = PropertyToID(L"g_AmbientTint");
            static inline size_t g_CurveScale = PropertyToID(L"g_CurveScale");
            static inline size_t g_MinCurve = PropertyToID(L"g_MinCurve");

            static inline size_t g_TargetSize = PropertyToID(L"g_TargetSize");
            static inline size_t g_SourceSize = PropertyToID(L"g_SourceSize");
            static inline size_t g_GBufferHIZSourceTexIndex = PropertyToID(L"g_GBufferHIZSourceTexIndex");
            static inline size_t g_GBufferHIZTargetTexIndex = PropertyToID(L"g_GBufferHIZTargetTexIndex");

            static inline size_t g_HIZTexIndex = PropertyToID(L"g_HIZTexIndex");
            static inline size_t g_HIZTexSize = PropertyToID(L"g_HIZTexSize");
            static inline size_t g_HIZMipmapCount = PropertyToID(L"g_HIZMipmapCount");
            static inline size_t g_EnableHIZ = PropertyToID(L"g_EnableHIZ");
            static inline size_t g_FrustumPlanes = PropertyToID(L"g_FrustumPlanes");
            static inline size_t g_TotalObjectCount = PropertyToID(L"g_TotalObjectCount");

            static inline size_t g_AABBInstanceDatasIndex = PropertyToID(L"g_AABBInstanceDatasIndex");
            static inline size_t g_AllIndirectCommandsIndex = PropertyToID(L"g_AllIndirectCommandsIndex");
            static inline size_t g_CulledIndirectCommandsUAVIndex = PropertyToID(L"g_CulledIndirectCommandsUAVIndex");
            static inline size_t g_CullCounterBufferUAVIndex = PropertyToID(L"g_CullCounterBufferUAVIndex");
            static inline size_t g_OccludedIndexBufferIndex = PropertyToID(L"g_OccludedIndexBufferIndex");
            static inline size_t g_Pass2DispatchArgsUAVIndex = PropertyToID(L"g_Pass2DispatchArgsUAVIndex");
        };

        struct MeshData
        {
            Matrix world_M;

            float opacity;
            float cutoff;
            UINT baseColorTexIndex;
            UINT normalTexIndex;

            UINT metallicTexIndex;
            UINT roughnessTexIndex;
            UINT specularTexIndex;
            float metallicIntensity;

            Vector4 baseColorTint;
            Vector4 emissionColorTint;

            float roughnessIntensity;
            float normalIntensity;
            UINT emissionColorIndex;
            float specular;

            int shadingModelID;
            Vector3 subsurfaceColor;

            float backLit;
            UINT useSpecGlossTex;
            Vector2 padding;
        };

        struct alignas(16) IndirectCommand
        {
            struct
            {
                UINT meshDataBufferIndex;
                UINT meshDataIndex;
            } pushConstants;

            // Full-model views. Draw arguments still carry each mesh's offset.
            D3D12_VERTEX_BUFFER_VIEW vertexBufferView;
            D3D12_INDEX_BUFFER_VIEW indexBufferView;
            D3D12_DRAW_INDEXED_ARGUMENTS drawArguments;
        };
        static_assert(offsetof(IndirectCommand, vertexBufferView) == 8);
        static_assert(offsetof(IndirectCommand, indexBufferView) == 24);
        static_assert(offsetof(IndirectCommand, drawArguments) == 40);
        static_assert(sizeof(IndirectCommand) == 64);

        struct alignas(16) AABBInstanceData
        {
            Vector3 Min;
            float pad0;
            Vector3 Max;
            float pad1;
        };
        static_assert(sizeof(AABBInstanceData) == 32);

        UINT m_displayWidth = 0;
        UINT m_displayHeight = 0;
        UINT m_cameraWidth = 0;
        UINT m_cameraHeight = 0;
        UINT m_HIZWidth = 1;
        UINT m_HIZHeight = 1;

        Matrix m_currMatrixP;
        Matrix m_currMatrixVP;
        Matrix m_currMatrixVP_I;
        Matrix m_jitterMatrixProj;
        Matrix m_currJitterMatrixVP;
        Matrix m_preJitterMatrixVP;

        std::vector<RenderTexture*> m_GBufferRTs{};
        std::vector<DX12BufferUpload*> m_uploads;
        std::vector<MeshData> m_meshDatas;
        std::vector<IndirectCommand> m_indirectCommands;
        std::vector<AABBInstanceData> m_aabbDatas;

        BufferHandle m_pMeshDataBuffer;
        BufferHandle m_pAllIndirectCommandsBuffer;
        BufferHandle m_pCulledIndirectCommandsBuffer;
        BufferHandle m_pAABBBuffer;
        BufferHandle m_pCullCounterBuffer;
        BufferHandle m_pOccludedIndexBuffer;
        BufferHandle m_pPass2DispatchArgsBuffer;
        std::array<BufferHandle, Counter_Readback_Slots> m_pCounterReadBackBuffers{};
        std::array<bool, Counter_Readback_Slots> m_hasReadbackData{};

        RenderTexture* m_pHIZTex = nullptr;
        bool m_isFirstFrame = true;
        uint64_t m_cachedTopologyVersion = 0;
        uint64_t m_cachedTransformVersion = 0;
        uint64_t m_cachedMaterialVersion = 0;
        UINT m_cachedItemCount = 0;
        ComPtr<ID3D12CommandSignature> m_pCommandSignature;
        ComPtr<ID3D12CommandSignature> m_pDispatchCommandSignature;

        std::vector<DX12TextureResource*> GetGBuffers();
        void EnsureGPUBuffers();
        void DestroyGPUBuffers();
        void CreateRTs();

        void UpdateCSVariant(UINT passIndex);
        void UpdateGBufferPassVariant(UINT passIndex);

        void UpdateTAAMatrices();
        void UploadSceneData(const std::vector<RenderItem>& renderItems, UINT itemCount);

        void BuildHiZ(const char* passTag);
        void CopyDepth(const char* passTag);
        void DoHIZ(const char* passTag);

        void ClearCounterBuffer();
        static std::vector<Vector4> ExtractFrustumPlanes(const Matrix& viewProj);
        void DoCullingPass1(UINT itemCount, bool useHiZ);
        void PreparePass2Args();
        void DoCullingPass2(UINT itemCount);

        void DrawGBufferPass(ElysiaEngine::FrameContext& context,
                             UINT maxCommandCount,
                             bool clearTargets,
                             UINT counterOffsetBytes);
        void CopyAndReadGPUCounter();
    };
}
