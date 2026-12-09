#include "stdafx.h"
#include "../public/VSMShadowTechnique.h"

#include <algorithm>
#include <cstdio>

#include "Editor/public/UserData.h"
#include "Programs/public/PIXHelper.h"
#include "Runtime/Core/public/DX12GraphicsContext.h"
#include "Runtime/Core/public/DX12Shader.h"
#include "Runtime/Engine/public/FrameContext.h"
#include "Runtime/RenderCore/public/BufferManager.h"
#include "Runtime/RenderCore/public/DX12Camera.h"
#include "Runtime/RenderCore/public/DX12Light.h"
#include "Runtime/RenderCore/public/LightManager.h"
#include "Runtime/RenderCore/public/PSOManager.h"
#include "Runtime/RenderCore/public/RenderTargetManager.h"
#include "Runtime/RenderCore/public/RenderTexture.h"
#include "Runtime/RenderCore/public/ShaderVariantManager.h"

namespace ElysiaRenderer
{
    using namespace ElysiaHelper;

    static constexpr int CLEAR_TABLE_GROUP_SIZE = 8;

    VSMShadowTechnique::~VSMShadowTechnique()
    {
        Deactivate();
    }

    void VSMShadowTechnique::Activate(ElysiaCore::DX12Device* pDevice)
    {
        assert(pDevice != nullptr);
        m_pDevice = pDevice;

        std::vector<ElysiaCore::ShaderPass> shaderPasses(std::begin(PassData), std::end(PassData));
        shaderPasses[CLEAR_TABLE_PASS].Environment.SetDefine(L"CLEAR_TABLE_GROUP_SIZE", CLEAR_TABLE_GROUP_SIZE);
        m_pMaterial = std::make_unique<Material>(m_pDevice, shaderPasses);

        AllocateResources();
        UpdatePipeline();
    }

    void VSMShadowTechnique::Deactivate()
    {
        ReleaseResources();
        m_pMaterial.reset();
        m_pDevice = nullptr;
    }

    void VSMShadowTechnique::OnSettingsChanged()
    {
        if (!m_pDevice)
            return;

        const auto& vsmParam = UserData::GetInstance().vsmParameter;
        const UINT desiredClipmapCount = ClampVSMClipmapCount(vsmParam.clipmapCount);
        const UINT desiredDimPages = GetVSMDimPages(vsmParam.virtualPageDim);
        const UINT desiredPoolPagesX = GetVSMPhysicalPoolPagesPerAxis(vsmParam.physicalPool);

        if (m_pPageTableRT != nullptr &&
            desiredClipmapCount == m_virtualShadowMap.ClipmapCount &&
            desiredDimPages == m_virtualShadowMap.DimPages &&
            desiredPoolPagesX == m_virtualShadowMap.PhysPoolPagesPerAxis)
        {
            return;
        }

        ReleaseResources();
        AllocateResources();
        UpdatePipeline();
    }

    void VSMShadowTechnique::UpdatePipeline()
    {
        if (!m_pMaterial)
            return;

        for (UINT i = 0; i < VSM_PASS_COUNT; ++i)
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
    }

    void VSMShadowTechnique::AllocateResources()
    {

        const FVirtualShadowMapClipmapConfig clipmapConfig = FVirtualShadowMapClipmapConfig::GetGlobal();
        const UINT physPoolPagesX =
            GetVSMPhysicalPoolPagesPerAxis(UserData::GetInstance().vsmParameter.physicalPool);

        m_virtualShadowMap.Configure(
            clipmapConfig.FirstLevel,
            clipmapConfig.ClipmapCount,
            clipmapConfig.DimPages,
            physPoolPagesX);

        const UINT64 pageTableWidth = m_virtualShadowMap.GetPageTableWidth();
        const UINT64 pageTableHeight = m_virtualShadowMap.GetPageTableHeight();
        const UINT64 physPoolResolution = m_virtualShadowMap.GetPhysicalPoolResolution();

        auto& rtManager = RenderTargetManager::GetInstance();
        m_pPageTableRT = rtManager.CreateRWRenderTexture(
            pageTableWidth,
            pageTableHeight,
            DXGI_FORMAT_R32_UINT,
            true,
            kPageTableRTName);

        m_pPageRequestRT = rtManager.CreateRWRenderTexture(
            pageTableWidth,
            pageTableHeight,
            DXGI_FORMAT_R32_UINT,
            true,
            kPageRequestRTName);

        m_pPhysicalPoolRT = rtManager.CreateRWRenderTexture(
            physPoolResolution,
            physPoolResolution,
            DXGI_FORMAT_R32_UINT,
            true,
            kPhysicalPoolRTName);

        m_pCascadeBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"VSM Cascade Buffer",
            .stride = sizeof(VSMCascadeData),
            .size = static_cast<UINT64>(kVSMMaxClipmapCount) * sizeof(VSMCascadeData),
            .viewFlags = GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::HostWritable,
            .isRawAccess = false,
        });

        m_pAllocCounterBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"VSM Alloc Counter Buffer",
            .stride = sizeof(UINT),
            .size = sizeof(UINT),
            .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
            .accessFlags = BufferAccessFlags::GPUOnly,
            .isRawAccess = false,
        });

        m_cascades.assign(m_virtualShadowMap.ClipmapCount, VSMCascadeData{});

        char logBuf[256];
        std::snprintf(
            logBuf,
            sizeof(logBuf),
            "[VSM] Allocated resources: Levels=%d..%d (%u), PageTable=%ux%u, PhysicalPool=%ux%u (%u pages).\n",
            m_virtualShadowMap.FirstLevel,
            m_virtualShadowMap.GetLastLevel(),
            m_virtualShadowMap.ClipmapCount,
            static_cast<UINT>(pageTableWidth),
            static_cast<UINT>(pageTableHeight),
            static_cast<UINT>(physPoolResolution),
            static_cast<UINT>(physPoolResolution),
            m_virtualShadowMap.MaxPhysicalPages);
        OutputDebugStringA(logBuf);
    }

    void VSMShadowTechnique::ReleaseResources()
    {
        auto& rtManager = RenderTargetManager::GetInstance();
        if (m_pPageTableRT != nullptr)
        {
            rtManager.DestroyRenderTexture(kPageTableRTName);
            m_pPageTableRT = nullptr;
        }
        if (m_pPageRequestRT != nullptr)
        {
            rtManager.DestroyRenderTexture(kPageRequestRTName);
            m_pPageRequestRT = nullptr;
        }
        if (m_pPhysicalPoolRT != nullptr)
        {
            rtManager.DestroyRenderTexture(kPhysicalPoolRTName);
            m_pPhysicalPoolRT = nullptr;
        }

        m_pCascadeBuffer.reset();
        m_pAllocCounterBuffer.reset();
        m_cascades.clear();
    }

    void VSMShadowTechnique::UpdateClipmaps(const DX12Camera& camera, const DX12Light& mainLight)
    {
        if (!m_pCascadeBuffer)
            return;

        const FVirtualShadowMapClipmapConfig clipmapConfig = FVirtualShadowMapClipmapConfig::GetGlobal();
        if (clipmapConfig.ClipmapCount != m_virtualShadowMap.ClipmapCount ||
            clipmapConfig.DimPages != m_virtualShadowMap.DimPages)
        {
            return;
        }

        m_clipmap.Update(camera, mainLight, m_virtualShadowMap, clipmapConfig);
        m_clipmap.FillCascadeData(m_cascades);

        const size_t copyCount = std::min(m_cascades.size(), static_cast<size_t>(kVSMMaxClipmapCount));
        if (copyCount > 0)
        {
            memcpy(m_pCascadeBuffer->GetMappedBuffer(),
                   m_cascades.data(),
                   copyCount * sizeof(VSMCascadeData));
        }
    }

    void VSMShadowTechnique::Execute(ShadowEvalContext& ctx)
    {
        if (!ctx.pShadowMaskRT || !ctx.pCommand)
            return;

        PIXHelper pix(ctx.pCommand->GetCommandList(), "VSM Shadow");

        if (ctx.pCamera != nullptr)
        {
            if (DX12DirectionLight* pMainLight = LightManager::GetInstance().GetMainLight())
            {
                UpdateClipmaps(*ctx.pCamera, *pMainLight);
            }
        }

        if (ctx.clearShadowMaskToLit)
        {
            ctx.clearShadowMaskToLit(ctx.pShadowMaskRT);
        }

        ClearTable(ctx);

        if (ctx.pGPUTimer)
        {
            ctx.pGPUTimer->GetTimeStamp(ctx.pCommand->GetCommandList(), "Shadow/VSM");
        }
    }

    void VSMShadowTechnique::ClearTable(ShadowEvalContext& ctx)
    {
        auto* command = ctx.pCommand;
        auto* material = m_pMaterial.get();
        auto passID = CLEAR_TABLE_PASS;

        const UINT dimPages = m_virtualShadowMap.DimPages;
        const UINT clipmapCount = m_virtualShadowMap.ClipmapCount;

        auto& passData = m_pMaterial->GetPassData(passID);
        const char* passName = passData.Name.c_str();
        PIXHelper pix(ctx.pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        ctx.pCommand->SetPipeline(pipelineStateData);
        ctx.bindSpaceResource(m_pMaterial.get(), passData, PER_FRAME_SPACE);

        command->AddBarrier(m_pPageRequestRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        command->AddBarrier(m_pPageTableRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        command->AddBarrier(m_pAllocCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        material->SetUINT(ShaderIDs::g_ClipmapCount, clipmapCount);
        material->SetUINT(ShaderIDs::g_DimPages, dimPages);
        material->SetUINT(ShaderIDs::g_PageRequestUAV, m_pPageRequestRT->GetUAVResourceHeapIndex());
        material->SetUINT(ShaderIDs::g_PageTableUAV, m_pPageTableRT->GetUAVResourceHeapIndex());
        material->SetUINT(ShaderIDs::g_AllocCounterUAV, m_pAllocCounterBuffer->GetUAVResourceHeapIndex());
        ctx.bindSpaceResource(m_pMaterial.get(), passData, PER_PASS_SPACE);

        const auto groupSize = passData.GetKernelThreadGroupSizes();
        ctx.pCommand->Dispatch2D(dimPages, dimPages * clipmapCount, groupSize.x, groupSize.y);

        command->AddUAVBarrier(m_pPageRequestRT, false);
        command->AddUAVBarrier(m_pPageTableRT, false);
        command->AddUAVBarrier(m_pAllocCounterBuffer);

        if (ctx.pGPUTimer)
            ctx.pGPUTimer->GetTimeStamp(ctx.pCommand->GetCommandList(), (std::string("Shadow/VSM") + passName).c_str());
    }
}