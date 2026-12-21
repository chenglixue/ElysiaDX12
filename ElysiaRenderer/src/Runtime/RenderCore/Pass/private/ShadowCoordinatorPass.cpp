#include "stdafx.h"
#include "../public/ShadowCoordinatorPass.h"

#include "../public/ClassicShadowTechnique.h"
#include "../public/VSMShadowTechnique.h"

#include "Editor/public/UserData.h"
#include "Programs/public/PIXHelper.h"
#include "Programs/public/RenderHelper.h"

#include "Runtime/Core/public/DX12Device.h"
#include "Runtime/Core/public/DX12GraphicsContext.h"
#include "Runtime/Core/public/DX12Shader.h"

#include "Runtime/RenderCore/public/BufferManager.h"
#include "Runtime/RenderCore/public/Material.h"
#include "Runtime/RenderCore/public/PSOManager.h"
#include "Runtime/RenderCore/public/RenderTargetManager.h"
#include "Runtime/RenderCore/public/RenderTexture.h"
#include "Runtime/RenderCore/public/ShaderVariantManager.h"

namespace ElysiaRenderer
{
    using namespace ElysiaCore;
    using namespace ElysiaHelper;

    std::unique_ptr<IShadowTechnique> CreateShadowTechnique(ShadowMethod method)
    {
        switch (method)
        {
        case ShadowMethod::ClassicShadowMap:
            return std::make_unique<ClassicShadowTechnique>();
        case ShadowMethod::VirtualShadowMap:
            return std::make_unique<VSMShadowTechnique>();
        default:
            return std::make_unique<ClassicShadowTechnique>();
        }
    }

    ShadowCoordinatorPass::ShadowCoordinatorPass()
        : BasePass()
    {
    }

    ShadowCoordinatorPass::~ShadowCoordinatorPass()
    {
        Dispose();
    }

    void ShadowCoordinatorPass::Dispose()
    {
        if (m_pActiveTechnique)
        {
            m_pActiveTechnique->Deactivate();
            m_pActiveTechnique.reset();
        }
        m_shadowData = {};
        m_bResetTAAHistory = true;
    }

    void ShadowCoordinatorPass::Configure()
    {
        m_shadowMaskWidth = static_cast<UINT>(
            std::floor(m_displaySize.x * UserData::GetInstance().taaParameter.sampleRate));
        m_shadowMaskHeight = static_cast<UINT>(
            std::floor(m_displaySize.y * UserData::GetInstance().taaParameter.sampleRate));

        for (UINT i = 0; i < m_ShadowMaskRTCount; ++i)
        {
            m_pShadowMaskRTs[i] = RenderTargetManager::GetInstance().CreateRWRenderTexture(
                m_shadowMaskWidth,
                m_shadowMaskHeight,
                DXGI_FORMAT_R8_UNORM,
                true,
                RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::ShadowMaskRTID) +
                    std::to_wstring(i));
        }

        m_shaderPasses.assign(std::begin(PassData), std::end(PassData));
        if (!m_pMaterial)
        {
            m_pMaterial = std::make_unique<Material>(m_pDevice, m_shaderPasses);
        }

        SwitchTechniqueIfNeeded(false);

        m_bResetTAAHistory = true;
        PublishShadowData();
        UpdatePipeline();
    }

    bool ShadowCoordinatorPass::SwitchTechniqueIfNeeded(bool waitForGpuIdle)
    {
        const ShadowMethod desiredMethod = UserData::GetInstance().shadowParameter.shadowMethod;
        if (m_pActiveTechnique && m_activeMethod == desiredMethod)
            return false;

        if (waitForGpuIdle && m_pDevice)
        {
            m_pDevice->WaitForIdle();
        }

        if (m_pActiveTechnique)
        {
            m_pActiveTechnique->Deactivate();
            m_pActiveTechnique.reset();
        }

        m_pActiveTechnique = CreateShadowTechnique(desiredMethod);
        m_activeMethod = desiredMethod;
        if (m_pActiveTechnique)
        {
            m_pActiveTechnique->Activate(m_pDevice);
        }

        m_bResetTAAHistory = true;
        PublishShadowData();
        return true;
    }

    void ShadowCoordinatorPass::PublishShadowData()
    {
        m_shadowData.pShadowCastRT =
            m_pActiveTechnique ? m_pActiveTechnique->GetDebugShadowMapRT() : nullptr;
        m_shadowData.pShadowMaskRT = m_pShadowMaskRTs[m_writeIndex];
        m_shadowData.pVSMDebugRT = m_pActiveTechnique ? m_pActiveTechnique->GetDebugVisualizeRT() : nullptr;

        if (!m_bShadowDataRegistered)
        {
            RenderPassResourceManager::GetInstance().Create<ShadowData>(&m_shadowData);
            m_bShadowDataRegistered = true;
        }
    }

    void ShadowCoordinatorPass::OnShadowResolutionChanged()
    {
        const bool switched = SwitchTechniqueIfNeeded(true);
        if (!switched && m_pActiveTechnique)
        {
            if (m_pDevice)
                m_pDevice->WaitForIdle();
            m_pActiveTechnique->OnSettingsChanged();
        }

        PublishShadowData();
        UpdatePipeline();
    }

    void ShadowCoordinatorPass::UpdatePipeline()
    {
        if (m_pMaterial)
        {
            // ShadowTAA and ClearShadowMask do not vary by shadow quality/type, so pin a single
            // valid keyword set from CS_ScreenSpaceShadow.hlsl to avoid duplicate PSOs.
            const std::vector<std::wstring> sharedKeywords = {L"SHADOW_QUALITY_LOW", L"HARD_SHADOW"};
            for (UINT i = 0; i < SHADOW_COORDINATOR_PASS_COUNT; ++i)
            {
                const auto passID = PassID(i);
                auto& passData = m_pMaterial->GetPassData(passID);
                auto* variantManager = passData.pShader->GetVariantManager();
                passData.pCurrVariantData = &variantManager->GetOrCompileVariantByNames(sharedKeywords);
                passData.pPipelineStateObject = PSOManager::GetInstance().GetComputePipelineState(
                    m_pDevice,
                    m_pMaterial.get(),
                    passID);
            }
        }

        if (m_pActiveTechnique)
        {
            m_pActiveTechnique->UpdatePipeline();
        }
    }

    void ShadowCoordinatorPass::BindSpaceResource(Material* pMaterial,
                                                  ::ElysiaRenderer::PassData& passData,
                                                  UINT8 spaceID)
    {
        assert(pMaterial != nullptr);
        auto* pCurrVariantData = passData.pCurrVariantData;
        assert(pCurrVariantData != nullptr);
        auto* pResourceLayout = pCurrVariantData->pMeshResourceLayout.get();
        assert(pResourceLayout != nullptr);

        if (!pResourceLayout->IsValidSpace(spaceID))
            return;

        if (spaceID != PER_FRAME_SPACE)
        {
            if (pResourceLayout->m_spaces[spaceID] != nullptr)
            {
                delete pResourceLayout->m_spaces[spaceID];
                pResourceLayout->m_spaces[spaceID] = nullptr;
            }

            const D3D12_GPU_VIRTUAL_ADDRESS gpuAddress = UploadMaterialConstants(
                BufferManager::GetInstance().GetUploadRingBuffer(),
                spaceID,
                pMaterial,
                pCurrVariantData,
                passData.PassIndex);
            auto newSpace = std::make_unique<PipelineResourceSpace>();
            newSpace->SetDynamicCBV(gpuAddress);
            newSpace->Lock();
            pResourceLayout->SetSpace(spaceID, newSpace.release());

            m_pCommand->SetPipelineResource(spaceID, pResourceLayout->m_spaces[spaceID]);
        }
        else
        {
            pResourceLayout->m_spaces[PER_FRAME_SPACE] =
                RenderResource::GetInstance().GetPerFrameBindResourceSpace(m_pDevice->GetFrameID());
            m_pCommand->SetPipelineResource(PER_FRAME_SPACE,
                                            pResourceLayout->m_spaces[PER_FRAME_SPACE]);
        }
    }

    void ShadowCoordinatorPass::ClearShadowMaskToLit(RenderTexture* pTargetRT)
    {
        if (!m_pMaterial || !pTargetRT)
            return;

        const auto passID = SHADOW_CLEAR_PASS;
        auto& passData = m_pMaterial->GetPassData(passID);
        PIXHelper pix(m_pCommand->GetCommandList(), "Clear Shadow Mask");

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(pTargetRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_ShadowMaskTexIndex,
                                 pTargetRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_ShadowMaskTexSize,
                                   GetScreenSize(m_shadowMaskWidth, m_shadowMaskHeight),
                                   passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            const auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(m_shadowMaskWidth, threadGroupSize.x),
                                 CeilDivide(m_shadowMaskHeight, threadGroupSize.y),
                                 threadGroupSize.z);
            m_pCommand->AddUAVBarrier(pTargetRT, false);
        }
        m_pCommand->AddBarrier(
            pTargetRT,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    void ShadowCoordinatorPass::Render(ElysiaEngine::FrameContext& context)
    {
        PIXHelper pix(m_pCommand->GetCommandList(), "Shadow Coordinator Pass");
        m_pCamera = context.pCamera;
        m_pGPUTimer = context.pGPUTimer;

        SwitchTechniqueIfNeeded(true);

        m_readIndex = m_writeIndex;
        m_writeIndex = (m_writeIndex + 1) % m_ShadowMaskRTCount;

        RenderTexture* pWriteRT = m_pShadowMaskRTs[m_writeIndex];
        PublishShadowData();

        if (!UserData::GetInstance().shadowParameter.EnableShadow || !m_pActiveTechnique)
        {
            m_shadowData.pVSMDebugRT = nullptr;
            ClearShadowMaskToLit(pWriteRT);
            m_bResetTAAHistory = true;
            return;
        }

        ShadowEvalContext evalCtx{};
        evalCtx.pDevice = m_pDevice;
        evalCtx.pCommand = m_pCommand;
        evalCtx.pCamera = m_pCamera;
        evalCtx.pGPUTimer = m_pGPUTimer;
        evalCtx.pRenderList = &context.GetRenderList();
        evalCtx.pShadowMaskRT = pWriteRT;
        evalCtx.shadowMaskWidth = m_shadowMaskWidth;
        evalCtx.shadowMaskHeight = m_shadowMaskHeight;
        evalCtx.bindSpaceResource = [this](Material* pMat, ::ElysiaRenderer::PassData& passData, UINT8 spaceID)
        {
            BindSpaceResource(pMat, passData, spaceID);
        };
        evalCtx.clearShadowMaskToLit = [this](RenderTexture* pTargetRT)
        {
            ClearShadowMaskToLit(pTargetRT);
        };

        m_pActiveTechnique->Execute(evalCtx);
        m_shadowData.pVSMDebugRT = m_pActiveTechnique->GetDebugVisualizeRT();

        if (m_bResetTAAHistory)
        {
            m_bResetTAAHistory = false;
        }
        else if (UserData::GetInstance().shadowParameter.EnableTAA)
        {
            DoTAA();
        }

        m_pCommand->AddBarrier(
            pWriteRT,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    void ShadowCoordinatorPass::DoTAA()
    {
        const auto passID = SHADOW_TAA_PASS;
        auto& passData = m_pMaterial->GetPassData(passID);
        const char* passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        RenderTexture* pReadRT = m_pShadowMaskRTs[m_readIndex];
        RenderTexture* pWriteRT = m_pShadowMaskRTs[m_writeIndex];
        m_pCommand->AddBarrier(pWriteRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_HistoryTexIndex, pReadRT->GetSRVResourceHeapIndex(), passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CurrTexIndex, pWriteRT->GetUAVResourceHeapIndex(), passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_ShadowMaskTexSize,
                                   GetScreenSize(m_shadowMaskWidth, m_shadowMaskHeight),
                                   passID);
            m_pMaterial->SetFloat(ShaderIDs::g_StaticBlendWeight,
                                  UserData::GetInstance().taaParameter.staticWeight,
                                  passID);
            m_pMaterial->SetFloat(ShaderIDs::g_DynamicBlendWeight,
                                  UserData::GetInstance().taaParameter.dynamicWeight,
                                  passID);
            m_pMaterial->SetFloat(ShaderIDs::g_MaxBlendWeight,
                                  UserData::GetInstance().taaParameter.maxWeight,
                                  passID);

            SetSpaceResource(passData, PER_PASS_SPACE);

            const auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(m_shadowMaskWidth, threadGroupSize.x),
                                 CeilDivide(m_shadowMaskHeight, threadGroupSize.y),
                                 threadGroupSize.z);
            m_pCommand->AddUAVBarrier(pWriteRT, false);
        }
        m_pCommand->AddBarrier(
            pWriteRT,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        if (m_pGPUTimer)
        {
            m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(),
                                      (std::string("Shadow/") + passName).c_str());
        }
    }
}
