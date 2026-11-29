#include "stdafx.h"
#include "../public/SSSRPass.h"

#include "Editor/public/UserData.h"
#include "Programs/public/PIXHelper.h"
#include "Editor/public/IMGUIHelper.h"
#include "Programs/public/Log.h"

#include "Runtime/Core/public/DX12GraphicsContext.h"
#include "Runtime/Core/public/DX12Shader.h"
#include "Runtime/Core/public/DX12Device.h"
#include "Runtime/Core/public/DX12RenderPassDescriptorHeap.h"
#include "Runtime/Core/public/DX12TextureBuffer.h"
#include "Runtime/Core/public/SwapChain.h"

#include "Runtime/RenderCore/public/AutoExposureUtility.h"
#include "Runtime/RenderCore/public/BufferManager.h"
#include "Runtime/RenderCore/public/RenderResource.h"
#include "Runtime/RenderCore/public/RenderTexture.h"
#include "Runtime/RenderCore/public/Material.h"
#include "Runtime/RenderCore/public/PSOManager.h"
#include "Runtime/RenderCore/public/RenderPassResourceManager.h"
#include "Runtime/RenderCore/public/RenderTargetManager.h"
#include "Runtime/RenderCore/public/ShaderVariantManager.h"
#include "Runtime/RenderCore/Pass/public/AutoExposurePass.h"
#include "Runtime/RenderCore/Pass/public/GBufferPass.h"

namespace ElysiaRenderer
{
    static constexpr int SSSR_SPD_GROUP_SIZE = 8;
    static constexpr int SSSR_TILE_CLASSIFY_GROUP_SIZE = 8;
    static constexpr int SSSR_INTERSECT_ARGS_GROUP_SIZE = 1;
    static constexpr int SSSR_INTERSECT_GROUP_SIZE = 8;
    static constexpr int SSSR_DENOISE_GROUP_SIZE = 8;
    static constexpr int SSSR_COMPOSITE_GROUP_SIZE = 8;

    SSSRPass::SSSRPass()
    {

    }

    SSSRPass::~SSSRPass()
    {
        Dispose();
    }

    void SSSRPass::DestroyGPUBuffers()
    {
        auto destroyBuffer = [](BufferHandle& handle)
        {
            if (handle)
            {
                BufferManager::GetInstance().DestoryBuffer(handle);
                handle.reset();
            }
        };

        destroyBuffer(m_pRayCounterBuffer);
        destroyBuffer(m_pRayListBuffer);
        destroyBuffer(m_pDenoiserTileListBuffer);
        destroyBuffer(m_pIntersectionIndirectArgsBuffer);
        destroyBuffer(m_pRayCounterReadBackBuffer);
        destroyBuffer(m_pIntersectionArgsReadBackBuffer);
    }

    void SSSRPass::Dispose()
    {
        DestroyGPUBuffers();
        m_pCommandSignature.Reset();
        m_pHIZRT = nullptr;
        m_pIntersectionOutputRT = nullptr;
        m_pRadianceRTs[0] = nullptr;
        m_pRadianceRTs[1] = nullptr;
        s_pLatestOutputRadianceRT = nullptr;
        m_pReprojectedRadianceRT = nullptr;
        m_pAverageRadianceRTs[0] = nullptr;
        m_pAverageRadianceRTs[1] = nullptr;
        m_pVarianceRTs[0] = nullptr;
        m_pVarianceRTs[1] = nullptr;
        m_pSampleCountRTs[0] = nullptr;
        m_pSampleCountRTs[1] = nullptr;
        m_pExtractedRoughnessRTs[0] = nullptr;
        m_pExtractedRoughnessRTs[1] = nullptr;
        m_pDepthHistoryRT = nullptr;
        m_pNormalHistoryRT = nullptr;
        m_pTileClassifyDebugRT = nullptr;
        m_historyIndex = 0;
        m_hasHistory = false;
        m_wasDenoiseEnabled = false;
        m_prevViewProjMatrix = Matrix::Identity;
    }

    void SSSRPass::Configure()
    {
        DestroyGPUBuffers();

        m_displayWidth = (UINT)m_displaySize.x;
        m_displayHeight = (UINT)m_displaySize.y;
        m_cameraWidth = (UINT)std::floor(m_displaySize.x * UserData::GetInstance().taaParameter.sampleRate);
        m_cameraHeight = (UINT)std::floor(m_displaySize.y * UserData::GetInstance().taaParameter.sampleRate);
        if (m_cameraWidth < 1)
            m_cameraWidth = 1;
        if (m_cameraHeight < 1)
            m_cameraHeight = 1;
        m_HIZWidth = m_cameraWidth;
        m_HIZHeight = m_cameraHeight;
        m_tileWidth = CeilDivide(m_cameraWidth, static_cast<UINT>(SSSR_DENOISE_GROUP_SIZE));
        m_tileHeight = CeilDivide(m_cameraHeight, static_cast<UINT>(SSSR_DENOISE_GROUP_SIZE));

        m_HIZMipmapCount = 1;
        {
            const UINT maxDim = std::max(m_HIZWidth, m_HIZHeight);
            if (maxDim > 1)
            {
                m_HIZMipmapCount = static_cast<UINT>(std::floor(std::log2(static_cast<double>(maxDim)))) + 1;
            }
            if (m_HIZMipmapCount < 1)
                m_HIZMipmapCount = 1;
            if (m_HIZMipmapCount > ElysiaHelper::MAX_TEXTURE_SUBRESOURCE_COUNT)
                m_HIZMipmapCount = ElysiaHelper::MAX_TEXTURE_SUBRESOURCE_COUNT;
        }

        m_pHIZRT = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R32_FLOAT,
            true,
            m_HIZMipmapCount,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::HIZRTID));

        uint32_t elementSize = 4;
        const uint32_t zeroCounter[4] = {};
        m_pRayCounterBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"SSSR Ray Counter Buffer",
            .stride = elementSize,
            .size = 4ull * elementSize,
            .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::GPUOnly,
            .InitData = zeroCounter,
        });

        m_pRayListBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"SSSR Ray List Buffer",
            .stride = elementSize,
            .size = static_cast<UINT64>(m_cameraWidth) * static_cast<UINT64>(m_cameraHeight) * elementSize,
            .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::GPUOnly,
        });

        m_pDenoiserTileListBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"SSSR Denoiser Tile List Buffer",
            .stride = elementSize,
            .size = static_cast<UINT64>(m_tileWidth) * static_cast<UINT64>(m_tileHeight) * elementSize,
            .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::GPUOnly,
        });

        m_pIntersectionOutputRT = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::IntersectionOutputRTID));
        m_pRadianceRTs[0] = m_pIntersectionOutputRT;
        s_pLatestOutputRadianceRT = m_pIntersectionOutputRT;
        m_pRadianceRTs[1] = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::RadiancePingPongRTID));

        m_pReprojectedRadianceRT = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::ReprojectedRadianceRTID));

        m_pAverageRadianceRTs[0] = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_tileWidth,
            m_tileHeight,
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::AverageRadiance0RTID));
        m_pAverageRadianceRTs[1] = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_tileWidth,
            m_tileHeight,
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::AverageRadiance1RTID));

        m_pVarianceRTs[0] = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::Variance0RTID));
        m_pVarianceRTs[1] = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::Variance1RTID));

        m_pSampleCountRTs[0] = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::SampleCount0RTID));
        m_pSampleCountRTs[1] = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::SampleCount1RTID));

        m_pExtractedRoughnessRTs[0] = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R8_UNORM,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::ExtractedRoughness0RTID));
        m_pExtractedRoughnessRTs[1] = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R8_UNORM,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::ExtractedRoughness1RTID));

        m_pDepthHistoryRT = RenderTargetManager::GetInstance().CreateRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R32_FLOAT,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::DepthHistoryRTID));
        m_pNormalHistoryRT = RenderTargetManager::GetInstance().CreateRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R10G10B10A2_UNORM,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::NormalHistoryRTID));

        m_historyIndex = 0;
        m_hasHistory = false;
        m_wasDenoiseEnabled = false;
        m_prevViewProjMatrix = Matrix::Identity;

        m_pTileClassifyDebugRT = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_cameraWidth,
            m_cameraHeight,
            DXGI_FORMAT_R8G8B8A8_UNORM,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::TileClassifyDebugRTID));

        const uint32_t zeroArgs[6] = {};
        m_pIntersectionIndirectArgsBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"SSSR Intersection Args Buffer",
            .stride = elementSize,
            .size = 6ull * elementSize,
            .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::GPUOnly,
            .InitData = zeroArgs,
            .isIndirectBuffer = true,
        });

        m_pRayCounterReadBackBuffer = BufferManager::GetInstance().CreateReadBackBuffer(
            sizeof(int),
            "SSSR Ray Counter Read Back Buffer");

        m_pIntersectionArgsReadBackBuffer = BufferManager::GetInstance().CreateReadBackBuffer(
            sizeof(UINT) * 6ull,
            "SSSR Intersection Args Read Back Buffer");

        m_shaderPasses.assign(std::begin(PassData), std::end(PassData));
        m_shaderPasses[SSSR_COPY_PASS].Environment.SetDefine(L"SSSR_SPD_GROUP_SIZE", SSSR_SPD_GROUP_SIZE);
        m_shaderPasses[SSSR_SPD_PASS].Environment.SetDefine(L"SSSR_SPD_GROUP_SIZE", SSSR_SPD_GROUP_SIZE);
        m_shaderPasses[SSSR_TILE_CLASSIFY_PASS].Environment.SetDefine(L"SSSR_TILE_CLASSIFY_GROUP_SIZE",
                                                                      SSSR_TILE_CLASSIFY_GROUP_SIZE);
        m_shaderPasses[SSSR_INTERSECT_ARGS_PASS].Environment.SetDefine(L"SSSR_INTERSECT_ARGS_GROUP_SIZE",
                                                                       SSSR_INTERSECT_ARGS_GROUP_SIZE);
        m_shaderPasses[SSSR_INTERSECT_ARGS_PASS].Environment.SetDefine(L"SSSR_INTERSECT_GROUP_SIZE",
                                                                       SSSR_INTERSECT_GROUP_SIZE);
        m_shaderPasses[SSSR_INTERSECT_PASS].Environment.SetDefine(L"SSSR_INTERSECT_GROUP_SIZE",
                                                                  SSSR_INTERSECT_GROUP_SIZE);
#if ELYSIA_SSSR_GPU_DENOISER_READY
        m_shaderPasses[SSSR_REPROJECT_PASS].Environment.SetDefine(L"SSSR_DENOISE_GROUP_SIZE", SSSR_DENOISE_GROUP_SIZE);
        m_shaderPasses[SSSR_PREFILTER_PASS].Environment.SetDefine(L"SSSR_DENOISE_GROUP_SIZE", SSSR_DENOISE_GROUP_SIZE);
        m_shaderPasses[SSSR_RESOLVE_TEMPORAL_PASS].Environment.SetDefine(
            L"SSSR_DENOISE_GROUP_SIZE",
            SSSR_DENOISE_GROUP_SIZE);
#endif
        m_shaderPasses[SSSR_COMPOSITE_PASS].Environment.SetDefine(L"SSSR_COMPOSITE_GROUP_SIZE",
                                                                  SSSR_COMPOSITE_GROUP_SIZE);

        m_pMaterial = std::make_unique<Material>(m_pDevice, m_shaderPasses);
        UpdatePipeline();
    }

    void SSSRPass::UpdatePipeline()
    {
        if (!m_pMaterial)
            return;

        for (UINT i = 0; i < SSSR_PASS_COUNT; ++i)
        {
            std::vector<std::wstring> enableKeywords{};

            auto passID = PassID(i);
            auto& passData = m_pMaterial->GetPassData(passID);
            auto VariantManager = passData.pShader->GetVariantManager();
            passData.pCurrVariantData = &VariantManager->GetOrCompileVariantByNames(enableKeywords);

            passData.pPipelineStateObject =
                PSOManager::GetInstance().GetComputePipelineState(
                    m_pDevice,
                    m_pMaterial.get(),
                    passID);
        }

        if (!m_pCommandSignature)
        {
            auto& passData = m_pMaterial->GetPassData(SSSR_INTERSECT_PASS);

            D3D12_INDIRECT_ARGUMENT_DESC args[1] = {};
            args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;

            D3D12_COMMAND_SIGNATURE_DESC desc = {};
            desc.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
            desc.NumArgumentDescs = 1;
            desc.pArgumentDescs = args;

            HRESULT hr = m_pDevice->GetDevice()->CreateCommandSignature(&desc,
                                                                        nullptr,
                                                                        IID_PPV_ARGS(&m_pCommandSignature));
            if (FAILED(hr))
            {
                ElysiaHelper::Log::Error("SSSR: CreateCommandSignature failed (0x%08X)", hr);
                m_pCommandSignature.Reset();
            }
        }
    }

    void SSSRPass::Render(FrameContext& context)
    {
        const auto& sssrParam = UserData::GetInstance().sssrParameter;
        const DebugMode debugMode = UserData::GetInstance().debugMode;
        const bool debugActive = IsSSSRDebugActive(debugMode, sssrParam);
        if (!sssrParam.enable && !debugActive)
        {
            m_hasHistory = false;
            m_wasDenoiseEnabled = false;
            return;
        }

        m_pCamera = context.pCamera;
        m_pGPUTimer = context.pGPUTimer;
        m_frameIndex = static_cast<UINT>(context.frameIndex);
        if (!m_pCamera || !m_pIntersectionOutputRT)
            return;

        if (!m_hasHistory || (sssrParam.enableDenoise && !m_wasDenoiseEnabled))
        {
            ClearDenoiserHistoryTargets();
            m_prevViewProjMatrix = m_pCamera->GetViewMat() * m_pCamera->GetProjMat();
            m_hasHistory = false;
        }
        m_wasDenoiseEnabled = sssrParam.enableDenoise;

        DoSPD();

        const bool needIntersect =
            sssrParam.enable || IsSSSRIntersectionDebugActive(debugMode, sssrParam);
        const bool needClassify =
            needIntersect || IsSSSRTileClassifyDebugActive(debugMode, sssrParam);
        if (needClassify)
        {
            DoClearRayCounter();
            DoTileClassify();
        }

        if (needIntersect)
        {
            DoIntersectionArgs();
            DoIntersection();

            const bool runDenoiser = sssrParam.enableDenoise && HasDenoiserPasses();
            if (runDenoiser)
            {
                DoReproject();
                DoPrefilter();
                DoResolveTemporal();
            }

            s_pLatestOutputRadianceRT = GetCurrentRadianceRT();

            // Leave Camera Color alone while the viewport is showing reflection only, LightingOnly, or GI debug views.
            if (sssrParam.enable &&
                !IsSSSRIntersectionDebugActive(debugMode, sssrParam) &&
                debugMode != DebugMode::LightingOnly &&
                debugMode != DebugMode::GI)
                DoComposite();

            UpdateHistoryBuffers(runDenoiser);
        }
    }

    void SSSRPass::ClearDenoiserHistoryTargets()
    {
        RenderTexture* historyTargets[] = {
            m_pRadianceRTs[0],
            m_pRadianceRTs[1],
            m_pReprojectedRadianceRT,
            m_pAverageRadianceRTs[0],
            m_pAverageRadianceRTs[1],
            m_pVarianceRTs[0],
            m_pVarianceRTs[1],
            m_pSampleCountRTs[0],
            m_pSampleCountRTs[1],
            m_pExtractedRoughnessRTs[0],
            m_pExtractedRoughnessRTs[1],
            m_pDepthHistoryRT,
            m_pNormalHistoryRT
        };

        for (RenderTexture* rt : historyTargets)
        {
            if (rt)
                m_pCommand->AddBarrier(rt, D3D12_RESOURCE_STATE_RENDER_TARGET, false);
        }
        m_pCommand->FlushBarrier();

        for (RenderTexture* rt : historyTargets)
        {
            if (rt)
                m_pCommand->ClearRenderTarget(rt, Color::Black);
        }

        for (RenderTexture* rt : historyTargets)
        {
            if (rt)
                m_pCommand->AddBarrier(rt, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        }
        m_pCommand->FlushBarrier();
    }

    void SSSRPass::UpdateHistoryBuffers(bool flipPingPong)
    {
        if (m_pHIZRT && m_pDepthHistoryRT)
        {
            m_pCommand->CopyTextureRegion(m_pHIZRT, m_pDepthHistoryRT, 0);
            m_pCommand->AddBarrier(m_pHIZRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
            m_pCommand->AddBarrier(m_pDepthHistoryRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        }

        if (m_pNormalHistoryRT)
        {
            RenderTexture* pGBuffer3 = RenderTargetManager::GetInstance().GetRenderTexture(
                GBufferPass::RenderTextureIDs::GBuffer3ID);
            if (pGBuffer3)
            {
                m_pCommand->CopyTexture(pGBuffer3, m_pNormalHistoryRT);
                m_pCommand->AddBarrier(pGBuffer3, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, false);
                m_pCommand->AddBarrier(m_pNormalHistoryRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
            }
        }
        m_pCommand->FlushBarrier();

        m_prevViewProjMatrix = m_pCamera->GetViewMat() * m_pCamera->GetProjMat();
        m_hasHistory = true;

        if (flipPingPong)
            m_historyIndex ^= 1u;
    }

    void SSSRPass::BindCommon(UINT passID)
    {
        const auto& sssrParam = UserData::GetInstance().sssrParameter;
        const Matrix viewMat = m_pCamera->GetViewMat();
        const Matrix projMat = m_pCamera->GetProjMat();
        const Matrix viewProjMat = viewMat * projMat;

        m_pMaterial->SetMatrix(ShaderIDs::viewMatrix, viewMat, passID);
        m_pMaterial->SetMatrix(ShaderIDs::viewMatrix_I, viewMat.Invert(), passID);
        m_pMaterial->SetMatrix(ShaderIDs::projMatrix, projMat, passID);
        m_pMaterial->SetMatrix(ShaderIDs::projMatrix_I, projMat.Invert(), passID);
        m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix, viewProjMat, passID);
        m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix_I, viewProjMat.Invert(), passID);
        m_pMaterial->SetMatrix(ShaderIDs::preViewProjMatrix, m_prevViewProjMatrix, passID);

        m_pMaterial->SetUINT(ShaderIDs::g_RayCounterBufferIndex,
                             m_pRayCounterBuffer->GetUAVResourceHeapIndex(),
                             passID);
        m_pMaterial->SetUINT(ShaderIDs::g_RayListBufferIndex,
                             m_pRayListBuffer->GetUAVResourceHeapIndex(),
                             passID);
        m_pMaterial->SetUINT(ShaderIDs::g_IntersectionOutputTexIndex,
                             GetCurrentRadianceRT()->GetUAVResourceHeapIndex(),
                             passID);

        m_pMaterial->SetUINT(ShaderIDs::g_FrameIndex, static_cast<UINT>(m_frameIndex), passID);
        m_pMaterial->SetUINT(ShaderIDs::g_HasHistory, m_hasHistory ? 1u : 0u, passID);
        m_pMaterial->SetFloat(ShaderIDs::g_RoughnessThreshold, sssrParam.roughnessThreshold, passID);
        m_pMaterial->SetFloat(ShaderIDs::g_TemporalStabilityFactor,
                              ClampSSSRTemporalStability(sssrParam.temporalStabilityFactor),
                              passID);
        m_pMaterial->SetFloat(ShaderIDs::g_TemporalVarianceThreshold,
                              ClampSSSRVarianceThreshold(sssrParam.temporalVarianceThreshold),
                              passID);
        m_pMaterial->SetUINT(ShaderIDs::g_VarianceGuidedTracingEnable,
                             sssrParam.enableVarianceGuidedTracing ? 1u : 0u,
                             passID);
        m_pMaterial->SetUINT(ShaderIDs::g_MaxAccumulatedSamples,
                             ClampSSSRMaxAccumulatedSamples(static_cast<int>(sssrParam.maxAccumulatedSamples)),
                             passID);
    }

    void SSSRPass::BindEnvironmentAndPreExposure(UINT passID)
    {
        const auto& envData = RenderPassResourceManager::GetInstance().Get<EnvironmentData>();
        const auto& skyboxTex = RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().skyboxTex;
        const UINT prefilteredEnvIndex =
            (envData.bPrefilteredEnvMapReady && envData.pPrefilteredEnvMap)
                ? envData.pPrefilteredEnvMap->GetSRVResourceHeapIndex()
                : skyboxTex.GetResourceHeapIndex();

        m_pMaterial->SetUINT(ShaderIDs::g_PrefilteredEnvMapIndex, prefilteredEnvIndex, passID);
        m_pMaterial->SetUINT(ShaderIDs::g_PreExposureScaleBufferIndex,
                             RenderPassResourceManager::GetInstance().Get<AutoExposureData>().pPreExposureBuffer->
                                                                      GetUAVResourceHeapIndex(),
                             passID);
        m_pMaterial->SetUINT(ShaderIDs::g_PreExposureEnable,
                             UsePreExposure(UserData::GetInstance().autoExposureParameter) ? 1u : 0u,
                             passID);
    }

    void SSSRPass::DoSPD()
    {
        auto CopyCameraDepthToSPD = [&]()
        {
            auto passID = SSSR_COPY_PASS;
            auto& passData = m_pMaterial->GetPassData(passID);
            auto passName = passData.Name.c_str();
            PIXHelper pix(m_pCommand->GetCommandList(), passName);

            PipelineInfo pipelineStateData{};
            pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
            m_pCommand->SetPipeline(pipelineStateData);
            SetSpaceResource(passData, PER_FRAME_SPACE);

            m_pCommand->AddBarrier(m_pHIZRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            {
                m_pMaterial->SetUINT(ShaderIDs::g_TargetTexIndex,
                                     m_pHIZRT->GetUAVResourceHeapIndex(0),
                                     passID);
                m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                       GetScreenSize(m_HIZWidth, m_HIZHeight),
                                       passID);

                SetSpaceResource(passData, PER_PASS_SPACE);

                auto threadGroupSize = passData.GetKernelThreadGroupSizes();
                m_pCommand->Dispatch(CeilDivide(m_HIZWidth, threadGroupSize.x),
                                     CeilDivide(m_HIZHeight, threadGroupSize.y),
                                     1);
            }
            m_pCommand->AddBarrier(m_pHIZRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("SSSR/") + passName).c_str());
        };

        CopyCameraDepthToSPD();

        auto passID = SSSR_SPD_PASS;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(m_pHIZRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        UINT64 currWidth = m_HIZWidth;
        UINT64 currHeight = m_HIZHeight;

        for (UINT i = 1; i < m_HIZMipmapCount; ++i)
        {
            auto lastWidth = currWidth;
            auto lastHeight = currHeight;
            currWidth = MathHelper::Max(UINT64(1), currWidth >> 1);
            currHeight = MathHelper::Max(UINT64(1), currHeight >> 1);

            m_pMaterial->SetUINT(ShaderIDs::g_SourceTexIndex,
                                 m_pHIZRT->GetUAVResourceHeapIndex(i - 1),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_TargetTexIndex,
                                 m_pHIZRT->GetUAVResourceHeapIndex(i),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                   GetScreenSize(currWidth, currHeight),
                                   passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_SourceSize,
                                   GetScreenSize(lastWidth, lastHeight),
                                   passID);

            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(currWidth, threadGroupSize.x),
                                 CeilDivide(currHeight, threadGroupSize.y),
                                 1);
            m_pCommand->AddUAVBarrier(m_pHIZRT);
        }
        m_pCommand->AddBarrier(m_pHIZRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("SSSR/") + passName).c_str());
    }

    void SSSRPass::DoClearRayCounter()
    {
        auto passID = SSSR_CLEAR_COUNTER_PASS;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(*m_pRayCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_RayCounterBufferIndex,
                                 m_pRayCounterBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            SetSpaceResource(passData, PER_PASS_SPACE);
            m_pCommand->Dispatch(1, 1, 1);
        }
        m_pCommand->AddUAVBarrier(m_pRayCounterBuffer, false);
        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("SSSR/") + passName).c_str());
    }

    void SSSRPass::DoTileClassify()
    {
        auto passID = SSSR_TILE_CLASSIFY_PASS;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        const auto& sssrParam = UserData::GetInstance().sssrParameter;
        const auto& envData = RenderPassResourceManager::GetInstance().Get<EnvironmentData>();
        const bool writeClassifyDebug =
            IsSSSRTileClassifyDebugActive(UserData::GetInstance().debugMode, sssrParam);
        const UINT currSlot = GetCurrentHistorySlot();
        const UINT prevSlot = GetPreviousHistorySlot();
        RenderTexture* currRadianceRT = GetCurrentRadianceRT();
        RenderTexture* currRoughnessRT = m_pExtractedRoughnessRTs[currSlot];
        RenderTexture* prevVarianceRT = m_pVarianceRTs[prevSlot];

        m_pCommand->AddBarrier(currRadianceRT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        m_pCommand->ClearRenderTarget(currRadianceRT, Color::Black);

        if (envData.bPrefilteredEnvMapReady && envData.pPrefilteredEnvMap)
            m_pCommand->AddBarrier(envData.pPrefilteredEnvMap, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        if (prevVarianceRT)
            m_pCommand->AddBarrier(prevVarianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(*m_pRayCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(*m_pRayListBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(*m_pDenoiserTileListBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        if (currRoughnessRT)
            m_pCommand->AddBarrier(currRoughnessRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(currRadianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (writeClassifyDebug)
            m_pCommand->AddBarrier(m_pTileClassifyDebugRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            BindCommon(passID);
            BindEnvironmentAndPreExposure(passID);

            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize, GetScreenSize(m_cameraWidth, m_cameraHeight), passID);
            m_pMaterial->SetFloat(ShaderIDs::g_RoughnessThreshold,
                                  sssrParam.roughnessThreshold,
                                  passID);
            m_pMaterial->SetUINT(ShaderIDs::g_SamplesPerQuad,
                                 ClampSSSRSamplesPerQuad(static_cast<int>(sssrParam.samplesPerQuad)),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_DenoiserTileListBufferIndex,
                                 m_pDenoiserTileListBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_VarianceHistoryTexIndex,
                                 prevVarianceRT ? prevVarianceRT->GetSRVResourceHeapIndex() : 0u,
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_ExtractedRoughnessTexIndex,
                                 currRoughnessRT ? currRoughnessRT->GetUAVResourceHeapIndex() : 0u,
                                 passID);
            // Always bind a valid UAV index; the shader skips writes when the view
            // sentinel is SSSR_TILE_CLASSIFY_DEBUG_DISABLED (0xFFFFFFFF).
            m_pMaterial->SetUINT(ShaderIDs::g_TileClassifyDebugTexIndex,
                                 m_pTileClassifyDebugRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_TileClassifyDebugView,
                                 writeClassifyDebug
                                     ? static_cast<UINT>(sssrParam.tileClassifyDebugView)
                                     : 0xFFFFFFFFu,
                                 passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(m_cameraWidth, threadGroupSize.x),
                                 CeilDivide(m_cameraHeight, threadGroupSize.y),
                                 1);
        }
        m_pCommand->AddBarrier(*m_pRayCounterBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(*m_pRayListBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(*m_pDenoiserTileListBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        if (currRoughnessRT)
            m_pCommand->AddBarrier(currRoughnessRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (writeClassifyDebug)
            m_pCommand->AddBarrier(m_pTileClassifyDebugRT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("SSSR/") + passName).c_str());
    }

    void SSSRPass::DoTileClassifyDebug()
    {
        uint32_t* pMappedData = nullptr;
        D3D12_RANGE readRange{0, sizeof(uint32_t)};

        HRESULT hr = m_pRayCounterReadBackBuffer->GetResource()->Map(
            0,
            &readRange,
            reinterpret_cast<void**>(&pMappedData));

        int m_rayCounter = 0;
        if (SUCCEEDED(hr))
        {
            m_rayCounter = *pMappedData;
            ElysiaHelper::Log::Info("SSSR Total Ray Counter: %i", m_rayCounter);

            D3D12_RANGE writeRange{0, 0};
            m_pRayCounterReadBackBuffer->GetResource()->Unmap(0, &writeRange);
        }
    }

    void SSSRPass::DoIntersectionArgs()
    {
        auto passID = SSSR_INTERSECT_ARGS_PASS;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(*m_pIntersectionIndirectArgsBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(*m_pRayCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_RayCounterBufferIndex,
                                 m_pRayCounterBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_IntersectionArgsBufferIndex,
                                 m_pIntersectionIndirectArgsBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->Dispatch(1, 1, 1);
        }
        m_pCommand->AddBarrier(*m_pIntersectionIndirectArgsBuffer,
                               D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT,
                               false);
        m_pCommand->AddUAVBarrier(m_pRayCounterBuffer);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("SSSR/") + passName).c_str());
    }

    void SSSRPass::DoIntersection()
    {
        if (!m_pCommandSignature)
            return;

        auto passID = SSSR_INTERSECT_PASS;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        const auto& sssrParam = UserData::GetInstance().sssrParameter;

        RenderTexture* currRadianceRT = GetCurrentRadianceRT();
        const auto& envData = RenderPassResourceManager::GetInstance().Get<EnvironmentData>();
        if (envData.bPrefilteredEnvMapReady && envData.pPrefilteredEnvMap)
            m_pCommand->AddBarrier(envData.pPrefilteredEnvMap, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(*m_pRayCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(*m_pRayListBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(m_pHIZRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        if (m_pCameraColorRT)
            m_pCommand->AddBarrier(m_pCameraColorRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currRadianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            BindCommon(passID);
            BindEnvironmentAndPreExposure(passID);
            m_pMaterial->SetFloat(ShaderIDs::g_Intensity,
                                  sssrParam.intensity < 0.0f ? 0.0f : sssrParam.intensity,
                                  passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                   GetScreenSize(m_cameraWidth, m_cameraHeight),
                                   passID);
            m_pMaterial->SetUINT(ShaderIDs::g_HIZTexIndex,
                                 m_pHIZRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CameraColorTexIndex,
                                 m_pCameraColorRT ? m_pCameraColorRT->GetSRVResourceHeapIndex() : 0u,
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_SobolNoiseTexIndex,
                                 RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().sobolNoiseTex->
                                                                          GetSRVResourceHeapIndex(),
                                 passID);
            const UINT maxMipLevel = m_HIZMipmapCount > 0 ? m_HIZMipmapCount - 1 : 0u;
            const UINT mostDetailedMip = std::min(
                ClampSSSRMostDetailedMip(static_cast<int>(sssrParam.mostDetailedMip)),
                maxMipLevel);
            m_pMaterial->SetUINT(ShaderIDs::g_MostDetailedMip,
                                 mostDetailedMip,
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_MinTraversalOccupancy,
                                 ClampSSSRMinTraversalOccupancy(static_cast<int>(sssrParam.minTraversalOccupancy)),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_MaxMipLevel,
                                 maxMipLevel,
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_MaxRayTrace,
                                 ClampSSSRMaxRaySteps(static_cast<int>(sssrParam.maxRaySteps)),
                                 passID);
            m_pMaterial->SetFloat(ShaderIDs::g_Thickness,
                                  sssrParam.thickness < 0.001f ? 0.001f : sssrParam.thickness,
                                  passID);

            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->GetCommandList()->ExecuteIndirect(m_pCommandSignature.Get(),
                                                          1,
                                                          m_pIntersectionIndirectArgsBuffer->GetResource().Get(),
                                                          0,
                                                          nullptr,
                                                          0);
        }
        m_pCommand->AddBarrier(currRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("SSSR/") + passName).c_str());
    }

    void SSSRPass::DoReproject()
    {
        if (!HasDenoiserPasses() || !m_pCommandSignature)
            return;

        const UINT passID = GetReprojectPassID();
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        const UINT currSlot = GetCurrentHistorySlot();
        const UINT prevSlot = GetPreviousHistorySlot();

        RenderTexture* currRadianceRT = m_pRadianceRTs[currSlot];
        RenderTexture* prevRadianceRT = m_pRadianceRTs[prevSlot];
        RenderTexture* currRoughnessRT = m_pExtractedRoughnessRTs[currSlot];
        RenderTexture* prevRoughnessRT = m_pExtractedRoughnessRTs[prevSlot];
        RenderTexture* prevAvgRadianceRT = m_pAverageRadianceRTs[prevSlot];
        RenderTexture* currAvgRadianceRT = m_pAverageRadianceRTs[currSlot];
        RenderTexture* prevVarianceRT = m_pVarianceRTs[prevSlot];
        RenderTexture* currVarianceRT = m_pVarianceRTs[currSlot];
        RenderTexture* prevSampleCountRT = m_pSampleCountRTs[prevSlot];
        RenderTexture* currSampleCountRT = m_pSampleCountRTs[currSlot];

        m_pCommand->AddBarrier(currRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(prevRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currRoughnessRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(prevRoughnessRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(m_pDepthHistoryRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(m_pNormalHistoryRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(prevAvgRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(prevVarianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(prevSampleCountRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(*m_pDenoiserTileListBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);

        m_pCommand->AddBarrier(m_pReprojectedRadianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(currAvgRadianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(currVarianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(currSampleCountRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            BindCommon(passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                   GetScreenSize(m_cameraWidth, m_cameraHeight),
                                   passID);
            m_pMaterial->SetUINT(ShaderIDs::g_DenoiserTileListBufferIndex,
                                 m_pDenoiserTileListBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_InRadianceTexIndex,
                                 currRadianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_RadianceHistoryTexIndex,
                                 prevRadianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_RoughnessTexIndex,
                                 currRoughnessRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_RoughnessHistoryTexIndex,
                                 prevRoughnessRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_DepthHistoryTexIndex,
                                 m_pDepthHistoryRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_NormalHistoryTexIndex,
                                 m_pNormalHistoryRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_AverageRadianceHistoryTexIndex,
                                 prevAvgRadianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_VarianceHistoryTexIndex,
                                 prevVarianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_SampleCountHistoryTexIndex,
                                 prevSampleCountRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_SobolNoiseTexIndex,
                                 RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().sobolNoiseTex->
                                                                          GetSRVResourceHeapIndex(),
                                 passID);

            m_pMaterial->SetUINT(ShaderIDs::g_OutReprojectedRadianceUAV,
                                 m_pReprojectedRadianceRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_OutAverageRadianceUAV,
                                 currAvgRadianceRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_OutVarianceUAV,
                                 currVarianceRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_OutSampleCountUAV,
                                 currSampleCountRT->GetUAVResourceHeapIndex(),
                                 passID);

            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->GetCommandList()->ExecuteIndirect(m_pCommandSignature.Get(),
                                                          1,
                                                          m_pIntersectionIndirectArgsBuffer->GetResource().Get(),
                                                          3 * sizeof(UINT),
                                                          nullptr,
                                                          0);
        }
        m_pCommand->AddBarrier(m_pReprojectedRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currAvgRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currVarianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currSampleCountRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("SSSR/") + passName).c_str());
    }

    void SSSRPass::DoPrefilter()
    {
        if (!HasDenoiserPasses() || !m_pCommandSignature)
            return;

        const UINT passID = GetPrefilterPassID();
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        const UINT currSlot = GetCurrentHistorySlot();
        const UINT prevSlot = GetPreviousHistorySlot();

        // History slots were consumed in DoReproject and are reused as Prefilter scratch outputs.
        RenderTexture* inRadianceRT = m_pRadianceRTs[currSlot];
        RenderTexture* outRadianceRT = m_pRadianceRTs[prevSlot];
        RenderTexture* currRoughnessRT = m_pExtractedRoughnessRTs[currSlot];
        RenderTexture* currAvgRadianceRT = m_pAverageRadianceRTs[currSlot];
        RenderTexture* inVarianceRT = m_pVarianceRTs[currSlot];
        RenderTexture* outVarianceRT = m_pVarianceRTs[prevSlot];
        RenderTexture* currSampleCountRT = m_pSampleCountRTs[currSlot];

        m_pCommand->AddBarrier(inRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currRoughnessRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currAvgRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(inVarianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currSampleCountRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(*m_pDenoiserTileListBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);

        m_pCommand->AddBarrier(outRadianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(outVarianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            BindCommon(passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                   GetScreenSize(m_cameraWidth, m_cameraHeight),
                                   passID);
            m_pMaterial->SetUINT(ShaderIDs::g_DenoiserTileListBufferIndex,
                                 m_pDenoiserTileListBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_InRadianceTexIndex,
                                 inRadianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_RoughnessTexIndex,
                                 currRoughnessRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_AverageRadianceTexIndex,
                                 currAvgRadianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_InVarianceTexIndex,
                                 inVarianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_InSampleCountTexIndex,
                                 currSampleCountRT->GetSRVResourceHeapIndex(),
                                 passID);

            m_pMaterial->SetUINT(ShaderIDs::g_OutRadianceUAV,
                                 outRadianceRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_OutVarianceUAV,
                                 outVarianceRT->GetUAVResourceHeapIndex(),
                                 passID);

            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->GetCommandList()->ExecuteIndirect(m_pCommandSignature.Get(),
                                                          1,
                                                          m_pIntersectionIndirectArgsBuffer->GetResource().Get(),
                                                          3 * sizeof(UINT),
                                                          nullptr,
                                                          0);
        }
        m_pCommand->AddBarrier(outRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(outVarianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("SSSR/") + passName).c_str());
    }

    void SSSRPass::DoResolveTemporal()
    {
        if (!HasDenoiserPasses() || !m_pCommandSignature)
            return;

        const UINT passID = GetResolveTemporalPassID();
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        const UINT currSlot = GetCurrentHistorySlot();
        const UINT prevSlot = GetPreviousHistorySlot();

        // Reads spatially filtered radiance/variance from prevSlot and writes final history to currSlot.
        RenderTexture* inRadianceRT = m_pRadianceRTs[prevSlot];
        RenderTexture* outRadianceRT = m_pRadianceRTs[currSlot];
        RenderTexture* currRoughnessRT = m_pExtractedRoughnessRTs[currSlot];
        RenderTexture* currAvgRadianceRT = m_pAverageRadianceRTs[currSlot];
        RenderTexture* inVarianceRT = m_pVarianceRTs[prevSlot];
        RenderTexture* outVarianceRT = m_pVarianceRTs[currSlot];
        RenderTexture* currSampleCountRT = m_pSampleCountRTs[currSlot];

        m_pCommand->AddBarrier(inRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(m_pReprojectedRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currRoughnessRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currAvgRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(inVarianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currSampleCountRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(*m_pDenoiserTileListBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);

        m_pCommand->AddBarrier(outRadianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(outVarianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            BindCommon(passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                   GetScreenSize(m_cameraWidth, m_cameraHeight),
                                   passID);
            m_pMaterial->SetUINT(ShaderIDs::g_DenoiserTileListBufferIndex,
                                 m_pDenoiserTileListBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_InRadianceTexIndex,
                                 inRadianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_ReprojectedRadianceTexIndex,
                                 m_pReprojectedRadianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_RoughnessTexIndex,
                                 currRoughnessRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_AverageRadianceTexIndex,
                                 currAvgRadianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_InVarianceTexIndex,
                                 inVarianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_InSampleCountTexIndex,
                                 currSampleCountRT->GetSRVResourceHeapIndex(),
                                 passID);

            m_pMaterial->SetUINT(ShaderIDs::g_OutRadianceUAV,
                                 outRadianceRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_OutVarianceUAV,
                                 outVarianceRT->GetUAVResourceHeapIndex(),
                                 passID);

            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->GetCommandList()->ExecuteIndirect(m_pCommandSignature.Get(),
                                                          1,
                                                          m_pIntersectionIndirectArgsBuffer->GetResource().Get(),
                                                          3 * sizeof(UINT),
                                                          nullptr,
                                                          0);
        }
        m_pCommand->AddBarrier(outRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(outVarianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("SSSR/") + passName).c_str());
    }

    void SSSRPass::DoComposite()
    {
        const auto& envData = RenderPassResourceManager::GetInstance().Get<EnvironmentData>();
        RenderTexture* currRadianceRT = GetCurrentRadianceRT();
        if (!m_pCameraColorRT || !currRadianceRT || !envData.bBRDFLUTReady || !envData.pBRDFLUT)
            return;

        auto passID = SSSR_COMPOSITE_PASS;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        const auto& sssrParam = UserData::GetInstance().sssrParameter;

        m_pCommand->AddBarrier(envData.pBRDFLUT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(currRadianceRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(m_pCameraColorRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetMatrix(ShaderIDs::viewMatrix, m_pCamera->GetViewMat(), passID);
            m_pMaterial->SetMatrix(ShaderIDs::projMatrix_I, m_pCamera->GetProjMat().Invert(), passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                   GetScreenSize(m_cameraWidth, m_cameraHeight),
                                   passID);
            m_pMaterial->SetFloat(ShaderIDs::g_Intensity,
                                  sssrParam.intensity < 0.0f ? 0.0f : sssrParam.intensity,
                                  passID);
            m_pMaterial->SetUINT(ShaderIDs::g_IntersectionOutputTexIndex,
                                 currRadianceRT->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CameraColorUAV,
                                 m_pCameraColorRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_BRDFLUTIndex,
                                 envData.pBRDFLUT->GetSRVResourceHeapIndex(),
                                 passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(m_cameraWidth, threadGroupSize.x),
                                 CeilDivide(m_cameraHeight, threadGroupSize.y),
                                 1);
        }
        m_pCommand->AddUAVBarrier(m_pCameraColorRT, false);
        m_pCommand->AddBarrier(m_pCameraColorRT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("SSSR/") + passName).c_str());
    }
}