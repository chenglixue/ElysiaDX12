#pragma once
#include <array>
#include "BasePass.h"
#include "Programs/public/SBTHelper.h"
#include "Runtime/RenderCore/public/RenderResource.h"

namespace ElysiaRenderer
{
    class RenderTexture;
}

namespace ElysiaRenderer
{
    using namespace ElysiaEngine;
    using namespace CAULDRON_DX12;
    using namespace ElysiaHelper;

    class GIPass : public BasePass
    {
    public:
        struct RenderTextureIDs
        {
            static inline size_t GIRTID = PropertyToID(L"GI RT");
            static inline size_t DistanceRTID = PropertyToID(L"Distance RT");
            static inline size_t IrradianceRTID = PropertyToID(L"Irradiance RT");
            static inline size_t ProbeOffsetIndexRTID = PropertyToID(L"Probe Offset Index RT");
        };
        struct ShaderIDs
        {
            static inline size_t g_TargetTexIndex = PropertyToID(L"g_TargetTexIndex");
            static inline size_t g_IrradianceTexIndex = PropertyToID(L"g_IrradianceTexIndex");
            static inline size_t g_DistanceTexIndex = PropertyToID(L"g_DistanceTexIndex");
            static inline size_t g_IrradianceTexSize = PropertyToID(L"g_IrradianceTexSize");
            static inline size_t g_DistanceTexSize = PropertyToID(L"g_DistanceTexSize");
            static inline size_t g_RayDataBufferIndex = PropertyToID(L"g_RayDataBufferIndex");
            static inline size_t g_GIDataBufferIndex = PropertyToID(L"g_GIDataBufferIndex");

            static inline size_t g_GridSpacing = PropertyToID(L"g_GridSpacing");
            static inline size_t g_GridOrigin = PropertyToID(L"g_GridOrigin");
            static inline size_t g_GridDimensions = PropertyToID(L"g_GridDimensions");
            static inline size_t g_ProbeScrollOffsets = PropertyToID(L"g_ProbeScrollOffsets");
            static inline size_t g_ProbeScrollDelta = PropertyToID(L"g_ProbeScrollDelta");
            static inline size_t g_CascadeDataBufferIndex = PropertyToID(L"g_CascadeDataBufferIndex");
            static inline size_t g_ProbeRadius = PropertyToID(L"g_ProbeRadius");
            static inline size_t g_RandomRotation = PropertyToID(L"g_RandomRotation");
            static inline size_t g_ProbeOffsetsIndex = PropertyToID(L"g_ProbeOffsetsIndex");
            static inline size_t g_ProbeStatesIndex = PropertyToID(L"g_ProbeStatesIndex");
            static inline size_t g_RelocationLUTIndex = PropertyToID(L"g_RelocationLUTIndex");
            static inline size_t g_StaticAABBIndex = PropertyToID(L"g_StaticAABBIndex");
            static inline size_t g_TLASIndex = PropertyToID(L"g_TLASIndex");
            static inline size_t g_SourceRayDataBufferIndex = PropertyToID(L"g_SourceRayDataBufferIndex");
            static inline size_t g_CompactedRayBufferIndex = PropertyToID(L"g_CompactedRayBufferIndex");
            static inline size_t g_CompactedIndicesBufferIndex = PropertyToID(L"g_CompactedIndicesBufferIndex");
            static inline size_t g_GlobalCounterBufferIndex = PropertyToID(L"g_GlobalCounterBufferIndex");
            static inline size_t g_IndirectArgsBufferIndex = PropertyToID(L"g_IndirectArgsBufferIndex");

            static inline size_t g_ProbeNormalBias = PropertyToID(L"g_ProbeNormalBias");
            static inline size_t g_ProbeViewBias = PropertyToID(L"g_ProbeViewBias");
            static inline size_t g_DDGIBlendWeight = PropertyToID(L"g_DDGIBlendWeight");
            static inline size_t g_DDGIEncodingGamma = PropertyToID(L"g_DDGIEncodingGamma");
            static inline size_t g_ProbeIrradianceThreshold = PropertyToID(L"g_ProbeIrradianceThreshold");
            static inline size_t g_ProbeBrightnessThreshold = PropertyToID(L"g_ProbeBrightnessThreshold");
            static inline size_t g_StaticAABBCount = PropertyToID(L"g_StaticAABBCount");
            static inline size_t g_ProbeOffsetIndexTexIndex = PropertyToID(L"g_ProbeOffsetIndexTexIndex");
            static inline size_t g_ProbeRelocationLUTBufferIndex = PropertyToID(L"g_ProbeRelocationLUTBufferIndex");
            static inline size_t g_DDGI_Probe_Num_Texels = PropertyToID(L"g_DDGI_Probe_Num_Texels");
            static inline size_t g_IsBlendIrradiance = PropertyToID(L"g_IsBlendIrradiance");

            static inline size_t viewMatrix = PropertyToID(L"viewMatrix");
            static inline size_t viewMatrix_I = PropertyToID(L"viewMatrix_I");
            static inline size_t projMatrix = PropertyToID(L"projMatrix");
            static inline size_t projMatrix_I = PropertyToID(L"projMatrix_I");
            static inline size_t viewProjMatrix = PropertyToID(L"viewProjMatrix");
            static inline size_t viewProjMatrix_I = PropertyToID(L"viewProjMatrix_I");
            static inline size_t pre_viewMatrix = PropertyToID(L"pre_viewMatrix");
            static inline size_t pre_viewMatrix_I = PropertyToID(L"pre_viewMatrix_I");
            static inline size_t pre_projMatrix = PropertyToID(L"pre_projMatrix");
            static inline size_t pre_projMatrix_I = PropertyToID(L"pre_projMatrix_I");
            static inline size_t pre_viewProjMatrix = PropertyToID(L"pre_viewProjMatrix");
            static inline size_t pre_viewProjMatrix_I = PropertyToID(L"pre_viewProjMatrix_I");
        };

        struct alignas(16) DDGICascadeData
        {
            Vector4 GridOrigin = Vector4::Zero;
            Vector4 GridSpacing = Vector4(2.0f, 2.0f, 2.0f, 0.0f);
            Vector4 ScrollOffsets = Vector4::Zero;
            Vector4 ScrollDelta = Vector4::Zero;
        };

        static inline constexpr UINT Cascade_Count = 2;
        static inline const UINT3 Grid_Dimensions = UINT3(24, 10, 24);
        static inline constexpr UINT Probes_Per_Cascade = 24 * 10 * 24;
        static inline constexpr UINT Probe_Count = Probes_Per_Cascade * Cascade_Count;
        static inline constexpr UINT Rays_Per_Probe = 128;

        static inline D3D12_VERTEX_BUFFER_VIEW m_vertexView;
        static inline D3D12_INDEX_BUFFER_VIEW m_indexView;
        static inline Vector3 m_gridSpacing = Vector3(2.0f, 2.0f, 2.0f);
        static inline Vector3 m_gridOrigin = Vector3::Zero;
        static inline DirectX::XMINT3 m_probeScrollOffsets = {0, 0, 0};
        static inline DirectX::XMINT3 m_probeScrollDelta = {0, 0, 0};
        static inline std::array<DDGICascadeData, Cascade_Count> m_cascades{};
        static inline BufferHandle m_vertexBuffer = nullptr;
        static inline BufferHandle m_indexBuffer = nullptr;
        static inline BufferHandle m_pRayDataBuffer = nullptr;
        static inline BufferHandle m_pInstanceDataBuffer = nullptr;
        static inline BufferHandle m_pProbeOffsetBuffer;
        static inline BufferHandle m_pProbeStateBuffer = nullptr;
        static inline BufferHandle m_pProbeRelocationLUTBuffer = nullptr;
        static inline BufferHandle m_pCascadeDataBuffer = nullptr;
        static inline BufferHandle m_pGIDataBuffer = nullptr;

        static inline RenderTexture* m_pProbeOffsetIndexRT = nullptr;
        static inline RenderTexture* m_pIrradianceRT = nullptr;
        static inline RenderTexture* m_pDistanceRT = nullptr;
        static inline constexpr UINT NumVertices = 12;
        static inline constexpr UINT NumIndices = 60;
        static inline Vector4 m_RandomRotation;

    public:
        GIPass();
        virtual ~GIPass() override;

        virtual void Configure() override;
        virtual void Render(FrameContext& context) override;
        virtual void Dispose() override;
        virtual void UpdatePipeline() override;

    private:
#define GI_PASS_LIST(X) \
        X(CLEAR_SCROLLED_PROBES,         "public\\GI\\CS_DDGI.hlsl",               true,  ClearScrolledProbes) \
        X(RELOCATE_PROBES_PASS,          "public\\GI\\CS_DDGI.hlsl",               true,  RelocateProbes) \
        X(CLEAR_PROBE_OFFSET_PASS,       "public\\GI\\CS_DDGI.hlsl",               true,  ClearProbeOffsetBuffer) \
        X(PROBE_IRRADIANCE_BLENDING,     "public\\GI\\CS_DDGI.hlsl",               true,  ProbeIrradianceBlending) \
        X(PROBE_DEPTH_BLENDING,          "public\\GI\\CS_DDGI.hlsl",               true,  ProbeDepthBlending) \
        X(UPDATE_PROBE_STATES,           "public\\GI\\CS_DDGI.hlsl",               true,  UpdateProbeStates) \
        X(RESET_PROBE_STATES,            "public\\GI\\CS_DDGI.hlsl",               true,  ResetProbeStates) \
        X(RESET_PROBE_OFFSET_INDEX,      "public\\GI\\CS_RrobeOffset.hlsl",        true,  ResetProbeOffsetIndex)
        DECLARE_SHADER_PASSES(GI_PASS_LIST, GI_PASS_COUNT);
#undef GI_PASS_LIST

        static constexpr float k_GoldenAngle = 2.39996322972865332f;
        static constexpr auto Max_RenderItem_Count = 10240;

        UINT m_frameIndex;
        UINT m_halfWidth;
        UINT m_halfHeight;
        UINT m_quarterWidth;
        UINT m_quarterHeight;

        RenderTexture* m_pGIRT = nullptr;

        /// --------------------------------------------
        /// DXR
        /// --------------------------------------------
        struct alignas(16) RayData
        {
            Vector3 Position;
            float hitDist;
            Vector3 Albedo;
            UINT hitKind;
            Vector4 Normal;
            Vector4 ShadingNormal;
        };
        struct alignas(16) GIData
        {
            Vector3 Irradiance;
            float Distance;
        };
        struct alignas(16) InstanceData
        {
            UINT BaseColorTexIndex;
            UINT NormalTexIndex;
            UINT MetallicTexIndex;
            UINT RoughnessTexIndex;

            UINT VertexOffset;
            UINT IndexOffset;
            UINT VertexBufferIndex;
            UINT IndexBufferIndex;

            Vector4 BaseColor;
        };
        struct alignas(16) CompactedRay
        {
            Vector4 Position;
            Vector4 Data;
        };
        struct alignas(16) AABBData
        {
            Vector3 Min;
            float pad0;
            Vector3 Max;
            float pad1;
        };
        struct alignas(16) Reservoir
        {
            Vector3 direction;
            float weightSum;
            Vector3 hitPos;
            float numSamples; // 见过的样本总数
            float hitDistance;
            float estimatorWeight; // 归一化权重 (用于最终补偿)
            uint packedNormal;
        };
        ComPtr<ID3D12Device5> m_pDevice5;
        SBTHelper m_stbHelper;
        ComPtr<IDxcBlob> m_DXRBlob;
        ComPtr<ID3D12RootSignature> m_pGlobalRootSig;
        ComPtr<ID3D12StateObject> m_pRTPSO;
        bool m_raytracingSbtReady = false;
        size_t m_sbtHitGroupCapacity = 0;
        mutable std::vector<std::wstring> m_tempStrings;
        uint64_t m_cachedTopologyVersion = 0;
        uint64_t m_cachedTransformVersion = 0;
        uint64_t m_cachedMaterialVersion = 0;
        std::vector<Entity*> m_cachedMeshEntities;
        std::vector<D3D12_RAYTRACING_INSTANCE_DESC> m_tlasInstanceDescs;
        BufferHandle m_pTLASBuffer = nullptr;
        BufferHandle m_pTLASScratchBuffer = nullptr;
        BufferHandle m_pTLASUploadBuffer = nullptr;
        BufferHandle m_pStaticAABBDataBuffer = nullptr;
        BufferHandle m_pCompactedRayDataBuffer = nullptr;
        BufferHandle m_pCompactedRayIndexBuffer = nullptr;
        BufferHandle m_pCounterBuffer = nullptr;
        BufferHandle m_pIndirectArgsBuffer = nullptr;
        BufferHandle m_pReservoirBuffer0 = nullptr;
        BufferHandle m_pReservoirBuffer1 = nullptr;
        BufferHandle m_pCurrReservoirBuffer = nullptr;
        BufferHandle m_pPreReservoirBuffer = nullptr;
        UINT m_currHistoryIndex = 0;
        std::vector<InstanceData> m_instanceDatas;
        std::vector<AABBData> m_AABBDatas;
        std::vector<UINT> m_probeStates = std::vector<UINT>(Probe_Count, 1);
        ComPtr<ID3D12CommandSignature> m_pCommandSignature;

#pragma region Vertices
        // 常量 X = 0.525731f, Z = 0.850651f 来自黄金分割比例，用于构建单位球体
        const
        float X = 0.525731f;
        const float Z = 0.850651f;
        const float N = 0.0f;
        const Vector3 m_probeVertices[NumVertices] =
        {
            Vector3(-X, N, Z), Vector3(X, N, Z), Vector3(-X, N, -Z), Vector3(X, N, -Z),
            Vector3(N, Z, X), Vector3(N, Z, -X), Vector3(N, -Z, X), Vector3(N, -Z, -X),
            Vector3(Z, X, N), Vector3(-Z, X, N), Vector3(Z, -X, N), Vector3(-Z, -X, N)
        };

#pragma endregion

#pragma region Indices
        // 20个面，60个索引 (CCW - 逆时针缠绕顺序)
        static constexpr INDEX_FORMAT m_probeIndices[NumIndices] =
        {
            0, 4, 1, 0, 9, 4, 9, 5, 4, 4, 5, 8, 4, 8, 1,
            8, 10, 1, 8, 3, 10, 5, 3, 8, 5, 2, 3, 2, 7, 3,
            7, 10, 3, 7, 6, 10, 7, 11, 6, 11, 0, 6, 0, 1, 6,
            6, 1, 10, 9, 0, 11, 9, 11, 2, 9, 2, 5, 7, 2, 11
        };
#pragma endregion

        bool m_volumeInitialized = false;
        bool m_prevFollowCamera = true;
        float m_prevFarCascadeScale = 3.0f;
        Vector3 m_prevProbeSpacing = Vector3::Zero;
        Vector3 m_prevManualOrigin = Vector3::Zero;
        std::array<DirectX::XMINT3, Cascade_Count> m_cascadeScrollOffsets{};
        std::array<DirectX::XMINT3, Cascade_Count> m_cascadeScrollDeltas{};

        void UpdateScrollingVolume();
        void ClearScrolledProbes();
        void InitProbeOffsetIndex();
        void ResetProbeStates();
        void UpdateProbeStates();
        void GenerateRay();
        void ResetCounterBuffer();
        void CalcCompactedRay();
        void CalcIndirectArgs();
        void CalcIrradiance();
        void ClearProbeOffset();
        void RelocateProbes();
        void ProbeBlend();
        void ProbeBlendIrradiance();
        void ProbeBlendDepth();

        ComPtr<IDxcBlob> CompileRaytracingLibrary(const std::wstring& fileName);
        void CreateRaytracingStateObject();
        void BuildRaytracingShaderTable(size_t entityCount);
        void CreateDXRRootSignature(ID3D12Device* pDevice);
        void RebuildCachedMeshList();
        void UploadInstanceData();
        void GenerateTLAS(const std::vector<Entity*>& entities);
        std::vector<D3D12_SAMPLER_DESC> GenerateSampler();

        void ComputeRandomRotation();
    };

    static Vector3 GetFibonacciDir(int i);
    static float GetDistScale(int i);
    static std::vector<Vector4> GenerateRelocationLUT(Vector3 probeSpacing);
}