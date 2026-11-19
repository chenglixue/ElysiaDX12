#include "stdafx.h"
#include "../public/OpaquePass.h"

#include "../public/GIPass.h"
#include "../public/ShadowPass.h"
#include "../public/ShadowProjectionPass.h"
#include "Editor/public/UserData.h"
#include "Programs/public/PIXHelper.h"
#include "Programs/public/SobolSequenceGenerator.h"

#include "Runtime/Core/public/DX12GraphicsContext.h"
#include "Runtime/Core/public/DX12Shader.h"
#include "Runtime/Core/public/DX12TextureBuffer.h"

#include "Runtime/RenderCore/public/RenderResource.h"
#include "Runtime/RenderCore/public/RenderTexture.h"
#include "Runtime/RenderCore/public/Material.h"
#include "Runtime/RenderCore/public/DX12Camera.h"

#include "Runtime/RenderCore/public/PSOManager.h"
#include "Runtime/RenderCore/public/CameraManager.h"
#include "Runtime/RenderCore/public/SceneManager.h"
#include "Runtime/Engine/ECS/public/Entity.h"
#include "Runtime/Engine/ECS/public/LightComponent.h"
#include "Runtime/RenderCore/public/AutoExposureUtility.h"
#include "Runtime/RenderCore/public/RenderPassResourceManager.h"
#include "Runtime/RenderCore/public/RenderTargetManager.h"
#include "Runtime/RenderCore/public/ShaderVariantManager.h"
#include "Runtime/RenderCore/public/SSSRUtility.h"

namespace ElysiaRenderer
{
    OpaquePass::OpaquePass()
        : BasePass()
    {
    }

    OpaquePass::~OpaquePass()
    {
        Dispose();
    }

    void OpaquePass::Dispose()
    {

    }

    void OpaquePass::Configure()
    {
        m_cameraWidth = std::floor(m_displaySize.x * UserData::GetInstance().taaParameter.sampleRate);
        m_cameraHeight = std::floor(m_displaySize.y * UserData::GetInstance().taaParameter.sampleRate);

        m_PreIntegrateSSSLUT = TextureManager::GetInstance().LoadResidentTexture(
            L"Tex\\Pre_Integrate_SSS_LUT.dds");
        m_PreIntegrateSSSNDFLUT = TextureManager::GetInstance().LoadResidentTexture(
            L"Tex\\Integrate_SSS_NDF_LUT.dds");

        m_shaderPasses.assign(std::begin(PassData), std::end(PassData));
        if (!m_pMaterial)
        {
            m_pMaterial = std::make_unique<Material>(m_pDevice, m_shaderPasses);
        }

        UpdatePipeline();
    }

    void OpaquePass::Render(ElysiaEngine::FrameContext& context)
    {
        m_pCamera = context.pCamera;
        m_pGPUTimer = context.pGPUTimer;

        PIXHelper pix(m_pCommand->GetCommandList(), "Opaque Light Pass");

        DrawLightingPass(context);
    }

    void OpaquePass::DrawLightingPass(ElysiaEngine::FrameContext& context)
    {
        auto passID = DRAW_LIGHT_PASS;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData
        {
            .m_pipelineStateObject = passData.pPipelineStateObject,
            .m_renderTargets = {m_pCameraColorRT->GetTexture()},
            .m_depthStencilTarget = m_pCameraDepthRT->GetTexture()
        };
        m_pCommand->SetPipeline(pipelineStateData);

        m_pMaterial->SetFloat4(ShaderIDs::g_RenderSize,
                               GetScreenSize(Vector2((UINT)m_pCameraColorRT->GetWidth(),
                                                     (UINT)m_pCameraColorRT->GetHeight())));
        m_pMaterial->SetMatrix(ShaderIDs::viewMatrix, m_pCamera->GetViewMat());
        m_pMaterial->SetMatrix(ShaderIDs::viewMatrix_I, m_pCamera->GetViewMat().Invert());
        m_pMaterial->SetMatrix(ShaderIDs::projMatrix, m_pCamera->GetProjMat());
        m_pMaterial->SetMatrix(ShaderIDs::projMatrix_I, m_pCamera->GetProjMat().Invert());
        m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix,
                               m_pCamera->GetViewMat() * m_pCamera->GetProjMat());
        m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix_I,
                               (m_pCamera->GetViewMat() * m_pCamera->GetProjMat()).Invert());

        m_pMaterial->SetFloat3(GIPass::ShaderIDs::g_GridDimensions,
                               Vector3(GIPass::Grid_Dimensions.x,
                                       GIPass::Grid_Dimensions.y,
                                       GIPass::Grid_Dimensions.z),
                               passID);
        m_pMaterial->SetFloat3(GIPass::ShaderIDs::g_GridOrigin,
                               GIPass::m_gridOrigin,
                               passID);
        m_pMaterial->SetFloat3(GIPass::ShaderIDs::g_GridSpacing,
                               GIPass::m_gridSpacing,
                               passID);
        m_pMaterial->SetUINT(GIPass::ShaderIDs::g_IrradianceTexIndex,
                             GIPass::m_pIrradianceRT->GetResourceHeapIndex(),
                             passID);
        m_pMaterial->SetUINT(GIPass::ShaderIDs::g_DistanceTexIndex,
                             GIPass::m_pDistanceRT->GetResourceHeapIndex(),
                             passID);
        m_pMaterial->SetFloat4(GIPass::ShaderIDs::g_IrradianceTexSize,
                               GetScreenSize(GIPass::m_pIrradianceRT->GetWidth(),
                                             GIPass::m_pIrradianceRT->GetHeight()),
                               passID);
        m_pMaterial->SetFloat4(GIPass::ShaderIDs::g_DistanceTexSize,
                               GetScreenSize(GIPass::m_pDistanceRT->GetWidth(),
                                             GIPass::m_pDistanceRT->GetHeight()),
                               passID);
        m_pMaterial->SetFloat(GIPass::ShaderIDs::g_ProbeNormalBias,
                              UserData::GetInstance().GIParameter.normalBias,
                              passID);
        m_pMaterial->SetFloat(GIPass::ShaderIDs::g_ProbeViewBias,
                              UserData::GetInstance().GIParameter.viewBias,
                              passID);
        m_pMaterial->SetFloat3(ShaderIDs::g_AmbientTint,
                               UserData::GetInstance().AmbientCubemapTint,
                               passID);
        // m_pMaterial->SetUInt(GIPass::ShaderIDs::g_ProbeOffsetsIndex,
        //                      GIPass::m_pProbeOffsetBuffer->GetResourceHeapIndex(),
        //                      passID);
        m_pMaterial->SetUINT(GIPass::ShaderIDs::g_ProbeStatesIndex,
                             GIPass::m_pProbeStateBuffer->GetResourceHeapIndex(),
                             passID);
        m_pMaterial->SetUINT(GIPass::ShaderIDs::g_ProbeOffsetIndexTexIndex,
                             GIPass::m_pProbeOffsetIndexRT->GetResourceHeapIndex(),
                             passID);
        m_pMaterial->SetUINT(GIPass::ShaderIDs::g_ProbeRelocationLUTBufferIndex,
                             GIPass::m_pProbeRelocationLUTBuffer->GetResourceHeapIndex(),
                             passID);
        m_pMaterial->SetFloat(GIPass::ShaderIDs::g_DDGIEncodingGamma,
                              UserData::GetInstance().GIParameter.gamma,
                              passID);
        m_pMaterial->SetFloat(ShaderIDs::g_AmbientIntensity,
                              UserData::GetInstance().AmbientCubemapIntensity,
                              passID);
        {
            UINT skyEnable = 0;
            Vector3 skyColor = Vector3::One;
            Vector3 lowerColor = Vector3::Zero;
            float skyIntensity = 1.f;
            float skyIndirect = 1.f;
            UINT lowerHemisphere = 1;
            if (ElysiaEngine::Entity* pSky = SceneManager::GetInstance().FindActiveSkyLight())
            {
                if (pSky->pLight)
                {
                    skyEnable = 1;
                    skyColor = pSky->pLight->color;
                    lowerColor = pSky->pLight->lowerHemisphereColor;
                    skyIntensity = pSky->pLight->intensity;
                    skyIndirect = pSky->pLight->indirectLightingIntensity;
                    lowerHemisphere = pSky->pLight->bLowerHemisphereIsBlack ? 1u : 0u;
                }
            }
            m_pMaterial->SetUINT(ShaderIDs::g_SkyLightEnable, skyEnable, passID);
            m_pMaterial->SetFloat(ShaderIDs::g_SkyLightIntensity, skyIntensity, passID);
            m_pMaterial->SetFloat(ShaderIDs::g_SkyLightIndirect, skyIndirect, passID);
            m_pMaterial->SetFloat3(ShaderIDs::g_SkyLightColor, skyColor, passID);
            m_pMaterial->SetFloat3(ShaderIDs::g_SkyLightLowerColor, lowerColor, passID);
            m_pMaterial->SetUINT(ShaderIDs::g_SkyLightLowerHemisphere, lowerHemisphere, passID);
        }
        m_pMaterial->SetUINT(ShaderIDs::g_DebugMode,
                             static_cast<UINT>(UserData::GetInstance().debugMode));
        m_pMaterial->SetUINT(ShaderIDs::g_ShadowMaskTexIndex,
                             ShadowProjectionPass::m_pShadowMaskRTs[ShadowProjectionPass::m_writeIndex]->
                             GetSRVResourceHeapIndex(),
                             passID);
        m_pMaterial->SetUINT(ShaderIDs::g_PreIntegrateSSSLUTIndex,
                             m_PreIntegrateSSSLUT.GetResourceHeapIndex(),
                             passID);
        m_pMaterial->SetUINT(ShaderIDs::g_PreIntegrateSSSNDFLUTIndex,
                             m_PreIntegrateSSSNDFLUT.GetResourceHeapIndex(),
                             passID);
        m_pMaterial->SetFloat(ShaderIDs::g_CurveScale,
                              UserData::GetInstance().subsurfaceScatterParameter.CurveScale,
                              passID);
        m_pMaterial->SetUINT(ShaderIDs::g_SHCoefficientsBufferIndex,
                             RenderPassResourceManager::GetInstance().Get<EnvironmentData>().pSHCoefficientsBuffer->
                                                                      GetResourceHeapIndex(),
                             passID);
        m_pMaterial->SetFloat(ShaderIDs::g_ScatterRadius,
                              UserData::GetInstance().subsurfaceScatterParameter.ScatterRadius,
                              passID);
        m_pMaterial->SetFloat(ShaderIDs::g_TransmissionScale,
                              UserData::GetInstance().subsurfaceScatterParameter.TransmissionScale,
                              passID);
        m_pMaterial->SetFloat(ShaderIDs::g_TransmissionRange,
                              UserData::GetInstance().subsurfaceScatterParameter.TransmissionRange,
                              passID);
        m_pMaterial->SetFloat(ShaderIDs::g_TransmissionEdgeGlow,
                              UserData::GetInstance().subsurfaceScatterParameter.TransmissionEdgeGlow,
                              passID);

        m_pMaterial->SetBool(ShaderIDs::g_EnableMultiScatter,
                             UserData::GetInstance().hairParameter.bEnableMultiScatter,
                             passID);
        m_pMaterial->SetBool(ShaderIDs::g_EnableR,
                             UserData::GetInstance().hairParameter.bEnableR,
                             passID);
        m_pMaterial->SetBool(ShaderIDs::g_EnableTT,
                             UserData::GetInstance().hairParameter.bEnableTT,
                             passID);
        m_pMaterial->SetBool(ShaderIDs::g_EnableTRT,
                             UserData::GetInstance().hairParameter.bEnableTRT,
                             passID);
        m_pMaterial->SetUINT(ShaderIDs::g_SobolNoiseTexIndex,
                             RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().sobolNoiseTex->
                                                                      GetSRVResourceHeapIndex(),
                             passID);
        const auto& userData = UserData::GetInstance();
        const auto& envData = RenderPassResourceManager::GetInstance().Get<EnvironmentData>();
        const auto& skyboxTex = RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().skyboxTex;
        const bool useSSSR =
            userData.sssrParameter.enable &&
            !IsSSSRIntersectionDebugActive(userData.debugMode, userData.sssrParameter);
        const bool enableSpecularIBL =
            (!useSSSR) && envData.bBRDFLUTReady && envData.pBRDFLUT != nullptr;
        const UINT brdfLUTIndex =
            envData.pBRDFLUT ? envData.pBRDFLUT->GetSRVResourceHeapIndex() : 0u;
        const UINT prefilteredEnvIndex =
            (envData.bPrefilteredEnvMapReady && envData.pPrefilteredEnvMap)
                ? envData.pPrefilteredEnvMap->GetSRVResourceHeapIndex()
                : skyboxTex.GetResourceHeapIndex();

        m_pMaterial->SetUINT(ShaderIDs::g_BRDFLUTIndex, brdfLUTIndex, passID);
        m_pMaterial->SetUINT(ShaderIDs::g_PrefilteredEnvMapIndex, prefilteredEnvIndex, passID);
        m_pMaterial->SetUINT(ShaderIDs::g_EnableSpecularIBL, enableSpecularIBL ? 1u : 0u, passID);
        m_pMaterial->SetUINT(ShaderIDs::g_PreExposureScaleBufferIndex,
                             RenderPassResourceManager::GetInstance().Get<AutoExposureData>().pPreExposureBuffer->GetUAVResourceHeapIndex(),
                             passID);
        m_pMaterial->SetUINT(ShaderIDs::g_PreExposureEnable,
                             UsePreExposure(userData.autoExposureParameter) ? 1u : 0u,
                             passID);
        SetSpaceResource(passData, PER_PASS_SPACE);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        if (enableSpecularIBL && envData.pBRDFLUT)
        {
            m_pCommand->AddBarrier(envData.pBRDFLUT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, false);
            if (envData.bPrefilteredEnvMapReady && envData.pPrefilteredEnvMap)
            {
                m_pCommand->AddBarrier(envData.pPrefilteredEnvMap,
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                       false);
            }
        }
        m_pCommand->AddBarrier(m_pCameraColorRT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        m_pCommand->AddBarrier(*envData.pSHCoefficientsBuffer,
                               D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        m_pCommand->SetDefaultViewportAndScissor(ElysiaHelper::UINT2(m_cameraWidth, m_cameraHeight));
        m_pCommand->SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        m_pCommand->DrawFullScreenTriangle();

        if (enableSpecularIBL && envData.pBRDFLUT)
        {
            m_pCommand->AddBarrier(envData.pBRDFLUT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
            if (envData.bPrefilteredEnvMapReady && envData.pPrefilteredEnvMap)
            {
                m_pCommand->AddBarrier(envData.pPrefilteredEnvMap,
                                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                       false);
            }
        }
        m_pCommand->AddBarrier(m_pCameraColorRT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        m_pCommand->AddBarrier(*envData.pSHCoefficientsBuffer,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("Lighting/") + passName).c_str());
    }

    void OpaquePass::UpdatePipeline()
    {
        if (!m_pMaterial)
            return;

        UpdateLightingPassVariant(DRAW_LIGHT_PASS);
    }

    void OpaquePass::UpdateLightingPassVariant(UINT passIndex)
    {
        std::vector<std::wstring> enableKeywords{};

        switch (UserData::GetInstance().shadowParameter.shadowQuality)
        {
        case ShadowQuality::Low:
        {
            enableKeywords.emplace_back(L"SHADOW_QUALITY_LOW");
            break;
        }
        case ShadowQuality::Middle:
        {
            enableKeywords.emplace_back(L"SHADOW_QUALITY_MIDDLE");
            break;
        }
        case ShadowQuality::High:
        {
            enableKeywords.emplace_back(L"SHADOW_QUALITY_HIGH");
            break;
        }
        case ShadowQuality::VeryHigh:
        {
            enableKeywords.emplace_back(L"SHADOW_QUALITY_VERYHIGH");
            break;
        }
        }
        switch (UserData::GetInstance().shadowParameter.shadowType)
        {
        case ShadowType::Hard:
        {
            enableKeywords.emplace_back(L"HARD_SHADOW");
            break;
        }
        case ShadowType::Soft:
        {
            enableKeywords.emplace_back(L"SOFT_SHADOW");
            break;
        }
        }

        auto& passData = m_pMaterial->GetPassData(passIndex);
        auto VariantManager = passData.pShader->GetVariantManager();
        passData.pCurrVariantData = &VariantManager->GetOrCompileVariantByNames(enableKeywords);

        RenderTargetDesc RTDesc = RenderTargetDesc
        {
            .m_renderTargetFormats = m_pCameraColorRT->GetFormat(),
            .m_numRenderTargets = 1,
            .m_depthStencilFormat = m_pCameraDepthRT->GetFormat()
        };
        passData.DepthStencilDesc.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
        passData.pPipelineStateObject = PSOManager::GetInstance().GetGraphicsPipelineState(
            m_pDevice,
            m_pMaterial.get(),
            passIndex,
            RTDesc);
    }
}