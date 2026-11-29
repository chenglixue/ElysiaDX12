#pragma once
#include "BasePass.h"
#include "Runtime/RenderCore/public/RenderResource.h"

// Flip to 1 once CS_Reproject.hlsl, CS_Prefilter.hlsl, and CS_ResolveTemporal.hlsl are added.
#ifndef ELYSIA_SSSR_GPU_DENOISER_READY
#define ELYSIA_SSSR_GPU_DENOISER_READY 1
#endif

namespace ElysiaRenderer
{
    class SSSRPass : public BasePass
    {
    public:
        struct RenderTextureIDs
        {
            static inline size_t HIZRTID = PropertyToID(L"HIZ RT");
            static inline size_t TileClassifyDebugRTID = PropertyToID(L"SSSR Tile Classify Debug RT");
            static inline size_t IntersectionOutputRTID = PropertyToID(L"SSSR Intersection Output RT");
            static inline size_t RadiancePingPongRTID = PropertyToID(L"SSSR Radiance PingPong RT");
            static inline size_t ReprojectedRadianceRTID = PropertyToID(L"SSSR Reprojected Radiance RT");
            static inline size_t AverageRadiance0RTID = PropertyToID(L"SSSR Average Radiance 0 RT");
            static inline size_t AverageRadiance1RTID = PropertyToID(L"SSSR Average Radiance 1 RT");
            static inline size_t Variance0RTID = PropertyToID(L"SSSR Variance 0 RT");
            static inline size_t Variance1RTID = PropertyToID(L"SSSR Variance 1 RT");
            static inline size_t SampleCount0RTID = PropertyToID(L"SSSR Sample Count 0 RT");
            static inline size_t SampleCount1RTID = PropertyToID(L"SSSR Sample Count 1 RT");
            static inline size_t ExtractedRoughness0RTID = PropertyToID(L"SSSR Extracted Roughness 0 RT");
            static inline size_t ExtractedRoughness1RTID = PropertyToID(L"SSSR Extracted Roughness 1 RT");
            static inline size_t DepthHistoryRTID = PropertyToID(L"SSSR Depth History RT");
            static inline size_t NormalHistoryRTID = PropertyToID(L"SSSR Normal History RT");
        };

        SSSRPass();
        virtual ~SSSRPass() override;

        virtual void Configure() override;
        virtual void Render(ElysiaEngine::FrameContext& context) override;
        virtual void UpdatePipeline() override;

        virtual void Dispose() override;

        static RenderTexture* GetLatestOutputRadianceRT() noexcept
        {
            return s_pLatestOutputRadianceRT;
        }

    private:
#if ELYSIA_SSSR_GPU_DENOISER_READY
#define SSSR_PASS_LIST(X) \
        X(SSSR_COPY_PASS,                    "public\\PostProcess\\SSSR\\CS_SPD.hlsl",                       true,  DoCopyRT) \
        X(SSSR_SPD_PASS,                     "public\\PostProcess\\SSSR\\CS_SPD.hlsl",                       true,  DoSPD) \
        X(SSSR_CLEAR_COUNTER_PASS,           "public\\PostProcess\\SSSR\\CS_TileClassify.hlsl",              true,  ClearRayCounter) \
        X(SSSR_TILE_CLASSIFY_PASS,           "public\\PostProcess\\SSSR\\CS_TileClassify.hlsl",              true,  DoTileClassify) \
        X(SSSR_INTERSECT_ARGS_PASS,          "public\\PostProcess\\SSSR\\CS_TileClassify.hlsl",              true,  DoIntersectArgs) \
        X(SSSR_INTERSECT_PASS,               "public\\PostProcess\\SSSR\\CS_Intersect.hlsl",                 true,  DoIntersect) \
        X(SSSR_REPROJECT_PASS,               "public\\PostProcess\\SSSR\\CS_Reproject.hlsl",                 true,  DoReproject) \
        X(SSSR_PREFILTER_PASS,               "public\\PostProcess\\SSSR\\CS_Prefilter.hlsl",                 true,  DoPrefilter) \
        X(SSSR_RESOLVE_TEMPORAL_PASS,        "public\\PostProcess\\SSSR\\CS_ResolveTemporal.hlsl",           true,  DoResolveTemporal) \
        X(SSSR_COMPOSITE_PASS,               "public\\PostProcess\\SSSR\\CS_Composite.hlsl",                 true,  Composite)
#else
#define SSSR_PASS_LIST(X) \
        X(SSSR_COPY_PASS,                    "public\\PostProcess\\SSSR\\CS_SPD.hlsl",                       true,  DoCopyRT) \
        X(SSSR_SPD_PASS,                     "public\\PostProcess\\SSSR\\CS_SPD.hlsl",                       true,  DoSPD) \
        X(SSSR_CLEAR_COUNTER_PASS,           "public\\PostProcess\\SSSR\\CS_TileClassify.hlsl",              true,  ClearRayCounter) \
        X(SSSR_TILE_CLASSIFY_PASS,           "public\\PostProcess\\SSSR\\CS_TileClassify.hlsl",              true,  DoTileClassify) \
        X(SSSR_INTERSECT_ARGS_PASS,          "public\\PostProcess\\SSSR\\CS_TileClassify.hlsl",              true,  DoIntersectArgs) \
        X(SSSR_INTERSECT_PASS,               "public\\PostProcess\\SSSR\\CS_Intersect.hlsl",                 true,  DoIntersect) \
        X(SSSR_COMPOSITE_PASS,               "public\\PostProcess\\SSSR\\CS_Composite.hlsl",                 true,  Composite)
#endif
        DECLARE_SHADER_PASSES(SSSR_PASS_LIST, SSSR_PASS_COUNT);
#undef SSSR_PASS_LIST

        static constexpr bool HasDenoiserPasses()
        {
#if ELYSIA_SSSR_GPU_DENOISER_READY
            return true;
#else
            return false;
#endif
        }

        static constexpr UINT GetReprojectPassID()
        {
#if ELYSIA_SSSR_GPU_DENOISER_READY
            return SSSR_REPROJECT_PASS;
#else
            return SSSR_PASS_COUNT;
#endif
        }

        static constexpr UINT GetPrefilterPassID()
        {
#if ELYSIA_SSSR_GPU_DENOISER_READY
            return SSSR_PREFILTER_PASS;
#else
            return SSSR_PASS_COUNT;
#endif
        }

        static constexpr UINT GetResolveTemporalPassID()
        {
#if ELYSIA_SSSR_GPU_DENOISER_READY
            return SSSR_RESOLVE_TEMPORAL_PASS;
#else
            return SSSR_PASS_COUNT;
#endif
        }

        UINT m_displayWidth = 0;
        UINT m_displayHeight = 0;
        UINT m_cameraWidth = 0;
        UINT m_cameraHeight = 0;
        UINT m_HIZWidth = 0;
        UINT m_HIZHeight = 0;
        UINT m_tileWidth = 0;
        UINT m_tileHeight = 0;

        UINT m_HIZMipmapCount = 1;

        UINT m_historyIndex = 0;
        bool m_hasHistory = false;
        bool m_wasDenoiseEnabled = false;
        Matrix m_prevViewProjMatrix = Matrix::Identity;

        RenderTexture* m_pHIZRT = nullptr;
        BufferHandle m_pRayCounterBuffer = nullptr;
        BufferHandle m_pIntersectionIndirectArgsBuffer = nullptr;
        BufferHandle m_pRayListBuffer = nullptr;
        BufferHandle m_pDenoiserTileListBuffer = nullptr;

        RenderTexture* m_pIntersectionOutputRT = nullptr;
        RenderTexture* m_pRadianceRTs[2] = {};
        static inline RenderTexture* s_pLatestOutputRadianceRT = nullptr;
        RenderTexture* m_pReprojectedRadianceRT = nullptr;
        RenderTexture* m_pAverageRadianceRTs[2] = {};
        RenderTexture* m_pVarianceRTs[2] = {};
        RenderTexture* m_pSampleCountRTs[2] = {};
        RenderTexture* m_pExtractedRoughnessRTs[2] = {};
        RenderTexture* m_pDepthHistoryRT = nullptr;
        RenderTexture* m_pNormalHistoryRT = nullptr;
        RenderTexture* m_pTileClassifyDebugRT = nullptr;

        BufferHandle m_pRayCounterReadBackBuffer;
        BufferHandle m_pIntersectionArgsReadBackBuffer;

        ComPtr<ID3D12CommandSignature> m_pCommandSignature;

        struct ShaderIDs
        {
            static inline size_t viewMatrix = PropertyToID(L"viewMatrix");
            static inline size_t viewMatrix_I = PropertyToID(L"viewMatrix_I");
            static inline size_t projMatrix = PropertyToID(L"projMatrix");
            static inline size_t projMatrix_I = PropertyToID(L"projMatrix_I");
            static inline size_t viewProjMatrix = PropertyToID(L"viewProjMatrix");
            static inline size_t viewProjMatrix_I = PropertyToID(L"viewProjMatrix_I");
            static inline size_t preViewProjMatrix = PropertyToID(L"preViewProjMatrix");

            static inline size_t g_SourceTexIndex = PropertyToID(L"g_SourceTexIndex");
            static inline size_t g_TargetTexIndex = PropertyToID(L"g_TargetTexIndex");
            static inline size_t g_HIZTexIndex = PropertyToID(L"g_HIZTexIndex");
            static inline size_t g_RayCounterBufferIndex = PropertyToID(L"g_RayCounterBufferIndex");
            static inline size_t g_RayListBufferIndex = PropertyToID(L"g_RayListBufferIndex");
            static inline size_t g_DenoiserTileListBufferIndex = PropertyToID(L"g_DenoiserTileListBufferIndex");
            static inline size_t g_IntersectionOutputTexIndex = PropertyToID(L"g_IntersectionOutputTexIndex");
            static inline size_t g_TileClassifyDebugTexIndex = PropertyToID(L"g_TileClassifyDebugTexIndex");
            static inline size_t g_TileClassifyDebugView = PropertyToID(L"g_TileClassifyDebugView");
            static inline size_t g_IntersectionArgsBufferIndex = PropertyToID(L"g_IntersectionArgsBufferIndex");
            static inline size_t g_SobolNoiseTexIndex = PropertyToID(L"g_SobolNoiseTexIndex");
            static inline size_t g_CameraColorTexIndex = PropertyToID(L"g_CameraColorTexIndex");
            static inline size_t g_CameraColorUAV = PropertyToID(L"g_CameraColorUAV");
            static inline size_t g_Intensity = PropertyToID(L"g_Intensity");
            static inline size_t g_PrefilteredEnvMapIndex = PropertyToID(L"g_PrefilteredEnvMapIndex");
            static inline size_t g_BRDFLUTIndex = PropertyToID(L"g_BRDFLUTIndex");
            static inline size_t g_PreExposureScaleBufferIndex = PropertyToID(L"g_PreExposureScaleBufferIndex");
            static inline size_t g_PreExposureEnable = PropertyToID(L"g_PreExposureEnable");

            // Denoiser textures (SRVs and UAVs)
            static inline size_t g_InRadianceTexIndex = PropertyToID(L"g_InRadianceTexIndex");
            static inline size_t g_RadianceHistoryTexIndex = PropertyToID(L"g_RadianceHistoryTexIndex");
            static inline size_t g_ReprojectedRadianceTexIndex = PropertyToID(L"g_ReprojectedRadianceTexIndex");
            static inline size_t g_OutRadianceUAV = PropertyToID(L"g_OutRadianceUAV");
            static inline size_t g_OutReprojectedRadianceUAV = PropertyToID(L"g_OutReprojectedRadianceUAV");

            static inline size_t g_AverageRadianceTexIndex = PropertyToID(L"g_AverageRadianceTexIndex");
            static inline size_t g_AverageRadianceHistoryTexIndex = PropertyToID(L"g_AverageRadianceHistoryTexIndex");
            static inline size_t g_OutAverageRadianceUAV = PropertyToID(L"g_OutAverageRadianceUAV");

            static inline size_t g_InVarianceTexIndex = PropertyToID(L"g_InVarianceTexIndex");
            static inline size_t g_VarianceHistoryTexIndex = PropertyToID(L"g_VarianceHistoryTexIndex");
            static inline size_t g_OutVarianceUAV = PropertyToID(L"g_OutVarianceUAV");

            static inline size_t g_InSampleCountTexIndex = PropertyToID(L"g_InSampleCountTexIndex");
            static inline size_t g_SampleCountHistoryTexIndex = PropertyToID(L"g_SampleCountHistoryTexIndex");
            static inline size_t g_OutSampleCountUAV = PropertyToID(L"g_OutSampleCountUAV");

            static inline size_t g_RoughnessTexIndex = PropertyToID(L"g_RoughnessTexIndex");
            static inline size_t g_RoughnessHistoryTexIndex = PropertyToID(L"g_RoughnessHistoryTexIndex");
            static inline size_t g_ExtractedRoughnessTexIndex = PropertyToID(L"g_ExtractedRoughnessTexIndex");

            static inline size_t g_DepthHistoryTexIndex = PropertyToID(L"g_DepthHistoryTexIndex");
            static inline size_t g_NormalHistoryTexIndex = PropertyToID(L"g_NormalHistoryTexIndex");

            static inline size_t g_DestTextureIndexID = PropertyToID(L"g_DestTextureIndex");
            static inline size_t g_TargetSize = PropertyToID(L"g_TargetSize");
            static inline size_t g_SourceSize = PropertyToID(L"g_SourceSize");
            static inline size_t g_RoughnessThreshold = PropertyToID(L"g_RoughnessThreshold");
            static inline size_t g_SamplesPerQuad = PropertyToID(L"g_SamplesPerQuad");
            static inline size_t g_MostDetailedMip = PropertyToID(L"g_MostDetailedMip");
            static inline size_t g_MinTraversalOccupancy = PropertyToID(L"g_MinTraversalOccupancy");
            static inline size_t g_MaxMipLevel = PropertyToID(L"g_MaxMipLevel");
            static inline size_t g_MaxRayTrace = PropertyToID(L"g_MaxRayTrace");
            static inline size_t g_Thickness = PropertyToID(L"g_Thickness");

            static inline size_t g_FrameIndex = PropertyToID(L"g_FrameIndex");
            static inline size_t g_HasHistory = PropertyToID(L"g_HasHistory");
            static inline size_t g_TemporalStabilityFactor = PropertyToID(L"g_TemporalStabilityFactor");
            static inline size_t g_TemporalVarianceThreshold = PropertyToID(L"g_TemporalVarianceThreshold");
            static inline size_t g_VarianceGuidedTracingEnable = PropertyToID(L"g_VarianceGuidedTracingEnable");
            static inline size_t g_MaxAccumulatedSamples = PropertyToID(L"g_MaxAccumulatedSamples");
        };

        UINT GetCurrentHistorySlot() const noexcept
        {
            return m_historyIndex & 1u;
        }

        UINT GetPreviousHistorySlot() const noexcept
        {
            return (m_historyIndex ^ 1u) & 1u;
        }

        RenderTexture* GetCurrentRadianceRT() const noexcept
        {
            return m_pRadianceRTs[GetCurrentHistorySlot()];
        }

        void DestroyGPUBuffers();
        void BindEnvironmentAndPreExposure(UINT passID);
        void ClearDenoiserHistoryTargets();
        void UpdateHistoryBuffers(bool flipPingPong);
        void DoSPD();
        void DoClearRayCounter();
        void DoTileClassify();
        void DoTileClassifyDebug();
        void DoIntersectionArgs();
        void DoIntersection();
        void DoReproject();
        void DoPrefilter();
        void DoResolveTemporal();
        void DoComposite();
        void BindCommon(UINT passID);
    };
}