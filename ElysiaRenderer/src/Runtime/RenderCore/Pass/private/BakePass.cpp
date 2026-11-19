#include "stdafx.h"
#include "../public/BakePass.h"

#include "../public/PreDrawPass.h"
#include "Editor/public/UserData.h"
#include "Programs/public/PIXHelper.h"

#include "Runtime/Core/public/DX12GraphicsContext.h"
#include "Runtime/Core/public/DX12TextureBuffer.h"
#include "Runtime/Core/public/DX12Shader.h"
#include "Runtime/Core/public/DX12UploadContext.h"
#include "Runtime/RenderCore/public/BakeManager.h"

#include "Runtime/RenderCore/public/RenderResource.h"
#include "Runtime/RenderCore/public/RenderTexture.h"
#include "Runtime/RenderCore/public/Material.h"
#include "Runtime/RenderCore/public/DX12Camera.h"
#include "Runtime/RenderCore/public/BufferManager.h"
#include "Runtime/RenderCore/public/RenderResource.h"
#include "Runtime/RenderCore/public/RenderTargetManager.h"
#include "Runtime/RenderCore/public/CameraManager.h"
#include "Runtime/RenderCore/public/PSOManager.h"
#include "Runtime/RenderCore/public/RenderPassResourceManager.h"
#include "Runtime/RenderCore/public/SceneManager.h"
#include "Runtime/RenderCore/public/ShaderVariantManager.h"

namespace ElysiaRenderer
{
    BakePass::BakePass()
    {

    }

    BakePass::~BakePass()
    {
        Dispose();
    }

    void BakePass::Dispose()
    {
    }

    void BakePass::Configure()
    {
        m_displayWidth = (UINT)m_displaySize.x;
        m_displayHeight = (UINT)m_displaySize.y;
        m_cameraWidth = std::floor(m_displaySize.x * UserData::GetInstance().taaParameter.sampleRate);
        m_cameraHeight = std::floor(m_displaySize.y * UserData::GetInstance().taaParameter.sampleRate);

        m_pSobolNoiseTex = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_SobolNoiseRTWidth,
            m_SobolNoiseRTHeight,
            DXGI_FORMAT_R8G8_UNORM,
            true,
            RenderResource::GetInstance().
            GetPropertyName(RenderTextureIDs::SobolNoiseTexID));
        RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().sobolNoiseTex = m_pSobolNoiseTex;

        m_subsurfaceScatterData =
        {
            .pPreIntegrateSSSLUT = RenderTargetManager::GetInstance().CreateRWRenderTexture(
                static_cast<UINT64>(1024),
                static_cast<UINT64>(1024),
                DXGI_FORMAT_R16G16B16A16_FLOAT,
                true,
                RenderResource::GetInstance().
                GetPropertyName(RenderTextureIDs::PreIntegrateSSSLUTID)),
            .pNDFLUT = RenderTargetManager::GetInstance().CreateRWRenderTexture(
                static_cast<UINT64>(1024),
                static_cast<UINT64>(1024),
                DXGI_FORMAT_R16_FLOAT,
                true,
                RenderResource::GetInstance().
                GetPropertyName(RenderTextureIDs::IntegrateSSSNDFLUTID))
        };
        RenderPassResourceManager::GetInstance().Create<SubsurfaceScatterData>(&m_subsurfaceScatterData);

        auto skyboxTex = RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().skyboxTex;
        UINT groupCountX = m_SHCoefficientsTempCount.x = CeilDivide(skyboxTex.GetWidth(), 8);
        UINT groupCountY = m_SHCoefficientsTempCount.y = CeilDivide(skyboxTex.GetHeight(), 8);
        UINT groupCountZ = m_SHCoefficientsTempCount.z = 6;
        auto SHCoefficientsTempCount = groupCountX * groupCountY * groupCountZ;
        if (!m_pSHCoefficientsTempBuffer || m_pSHCoefficientsTempBuffer->GetResourceDesc().Width != AlignU32(
                (UINT)sizeof(SHCoefficientData) * SHCoefficientsTempCount,
                D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT))
        {
            m_pSHCoefficientsTempBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"SH Coefficients Temp Buffer",
                .stride = sizeof(SHCoefficientData),
                .size = sizeof(SHCoefficientData) * SHCoefficientsTempCount,
                .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
                .accessFlags = BufferAccessFlags::GPUOnly,
                .isRawAccess = false
            });
            m_bIsBakeSHCoefficients = false;
        }

        if (!m_GIData.pSHCoefficientsBuffer)
        {
            m_GIData.pSHCoefficientsBuffer = BufferManager::GetInstance().CreateBuffer(
                BufferCreationDesc
                {
                    .name = L"SH Coefficients Buffer",
                    .stride = sizeof(Vector4),
                    .size = sizeof(Vector4) * 9,
                    .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
                    .accessFlags = BufferAccessFlags::GPUOnly,
                    .isRawAccess = false
                });
            m_bIsBakeSHCoefficients = false;
        }

        auto* prevBRDFLUT = m_GIData.pBRDFLUT;
        m_GIData.pBRDFLUT = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_BRDFLUTSize,
            m_BRDFLUTSize,
            DXGI_FORMAT_R16G16_FLOAT,
            true,
            1,
            L"PreIntegrateBRDFLUT");
        if (m_GIData.pBRDFLUT != prevBRDFLUT)
        {
            m_bIsBakeBRDFLUT = false;
            m_GIData.bBRDFLUTReady = false;
        }

        auto* prevPrefilteredEnvMap = m_GIData.pPrefilteredEnvMap;
        m_GIData.pPrefilteredEnvMap = RenderTargetManager::GetInstance().CreateRWCubeRenderTexture(
            m_PrefilteredEnvSize,
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            true,
            m_PrefilteredEnvMipCount,
            L"PrefilteredEnvMap");
        if (m_GIData.pPrefilteredEnvMap != prevPrefilteredEnvMap)
        {
            m_bIsBakePrefilteredEnvMap = false;
            m_GIData.bPrefilteredEnvMapReady = false;
        }

        RenderPassResourceManager::GetInstance().Create<EnvironmentData>(&m_GIData);

        m_shaderPasses.assign(std::begin(PassData), std::end(PassData));
        if (!m_pMaterial)
        {
            m_pMaterial = std::make_unique<Material>(m_pDevice, m_shaderPasses);
        }
        UpdatePipeline();
    }

    void BakePass::UpdatePipeline()
    {
        if (!m_pMaterial)
            return;

        for (UINT i = 0; i < BAKE_PASS_COUNT; ++i)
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

    void BakePass::Render(ElysiaEngine::FrameContext& context)
    {
        m_pCamera = context.pCamera;
        m_pGPUTimer = context.pGPUTimer;

        DoSobolNoise();
        DoPreIntegrateBRDF();
        DoPrefilterEnvMap();
        DoSHCoefficients();
        DoPreIntegrateSSSLUT();
        DoIntegrateSSSNDFLUT();
    }

    void BakePass::DoSobolNoise()
    {
        auto passID = CS_CALC_SOBOL_NOISE;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(m_pSobolNoiseTex, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_SobolNoiseTexIndex,
                                 m_pSobolNoiseTex->GetUAVResourceHeapIndex(),
                                 passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(m_SobolNoiseRTWidth, threadGroupSize.x),
                                 CeilDivide(m_SobolNoiseRTHeight, threadGroupSize.y),
                                 1);
        }
        m_pCommand->AddBarrier(m_pSobolNoiseTex, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("Sobol Noise/") + passName).c_str());

    }

    void BakePass::DoPreIntegrateBRDF()
    {
        if (m_bIsBakeBRDFLUT || !m_GIData.pBRDFLUT)
            return;

        auto passID = CS_PRE_INTEGRATE_BRDF;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        auto* targetRT = m_GIData.pBRDFLUT;
        m_pCommand->AddBarrier(targetRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                   GetScreenSize(m_BRDFLUTSize, m_BRDFLUTSize),
                                   passID);
            m_pMaterial->SetUINT(ShaderIDs::g_BRDFLUTUAVIndex,
                                 targetRT->GetUAVResourceHeapIndex(),
                                 passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(m_BRDFLUTSize, threadGroupSize.x),
                                 CeilDivide(m_BRDFLUTSize, threadGroupSize.y),
                                 1);
        }
        m_pCommand->AddBarrier(targetRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_bIsBakeBRDFLUT = true;
        m_GIData.bBRDFLUTReady = true;
        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("Bake/") + passName).c_str());
    }

    void BakePass::DoPrefilterEnvMap()
    {
        auto& skyboxTex = RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().skyboxTex;
        auto* skyboxResource = TextureManager::GetInstance().GetTexture(skyboxTex);
        if (!skyboxResource || !skyboxResource->GetIsReady() || !m_GIData.pPrefilteredEnvMap)
            return;

        const UINT skyboxHeapIndex = skyboxTex.GetResourceHeapIndex();
        if (m_bIsBakePrefilteredEnvMap && m_BakedSkyboxHeapIndex == skyboxHeapIndex)
            return;

        auto passID = CS_PREFILTER_ENVMAP;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        auto* targetRT = m_GIData.pPrefilteredEnvMap;
        m_pCommand->AddBarrier(targetRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            for (UINT16 mip = 0; mip < m_PrefilteredEnvMipCount; ++mip)
            {
                const UINT mipSize = (m_PrefilteredEnvSize >> mip) > 1u ? (m_PrefilteredEnvSize >> mip) : 1u;
                const float roughness = m_PrefilteredEnvMipCount > 1
                                            ? static_cast<float>(mip) / static_cast<float>(m_PrefilteredEnvMipCount - 1)
                                            : 0.0f;

                m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                       GetScreenSize(mipSize, mipSize),
                                       passID);
                m_pMaterial->SetFloat(ShaderIDs::g_Roughness, roughness, passID);
                m_pMaterial->SetUINT(ShaderIDs::g_PrefilteredEnvMipUAVIndex,
                                     targetRT->GetUAVResourceHeapIndex(mip),
                                     passID);
                m_pMaterial->SetUINT(ShaderIDs::g_SourceEnvTexIndex,
                                     skyboxHeapIndex,
                                     passID);
                SetSpaceResource(passData, PER_PASS_SPACE);

                m_pCommand->Dispatch(CeilDivide(mipSize, threadGroupSize.x),
                                     CeilDivide(mipSize, threadGroupSize.y),
                                     6);
            }
            m_pCommand->AddUAVBarrier(targetRT, false);
        }
        m_pCommand->AddBarrier(targetRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_bIsBakePrefilteredEnvMap = true;
        m_BakedSkyboxHeapIndex = skyboxHeapIndex;
        m_GIData.bPrefilteredEnvMapReady = true;
        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("Bake/") + passName).c_str());
    }

    void BakePass::DoPreIntegrateSSSLUT()
    {
        if (!BakeManager::GetInstance().ConsumeMasks(EBakeTaskFlags::SSSLut))
            return;

        auto passID = CS_PRE_INTEGRATE_SSS;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        auto targetRT = m_subsurfaceScatterData.pPreIntegrateSSSLUT;
        m_pCommand->AddBarrier(targetRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_PreIntegrateSSSLUTIndex,
                                 targetRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                   GetScreenSize(targetRT->GetWidth(), targetRT->GetHeight()),
                                   passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(targetRT->GetWidth(), threadGroupSize.x),
                                 CeilDivide(targetRT->GetHeight(), threadGroupSize.y),
                                 threadGroupSize.z);
            m_pCommand->AddUAVBarrier(targetRT, false);
        }
        m_pCommand->AddBarrier(targetRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pCommand->GetCommandList()->Close();
        ID3D12CommandList* ppCommandLists[] = {m_pCommand->GetCommandList()};
        m_pDevice->GetDirectQueue()->ExecuteCommandLists(1, ppCommandLists);
        m_pDevice->WaitForIdle();

        SaveTexToLocal(L"Pre_Integrate_SSS_LUT.png",
                       DXGI_FORMAT_R16G16B16A16_UNORM,
                       m_pDevice->GetDirectQueue(),
                       targetRT->GetResource());

        m_pCommand->Reset();
    }

    void BakePass::DoIntegrateSSSNDFLUT()
    {
        if (!BakeManager::GetInstance().ConsumeMasks(EBakeTaskFlags::SSSNDFLut))
            return;

        auto passID = CS_INTEGRATE_SSS_NDF;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        auto targetRT = m_subsurfaceScatterData.pNDFLUT;
        m_pCommand->AddBarrier(targetRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_IntegrateSSSNDFLUTIndex,
                                 targetRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                   GetScreenSize(targetRT->GetWidth(), targetRT->GetHeight()),
                                   passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(targetRT->GetWidth(), threadGroupSize.x),
                                 CeilDivide(targetRT->GetHeight(), threadGroupSize.y),
                                 threadGroupSize.z);
            m_pCommand->AddUAVBarrier(targetRT, false);
        }
        m_pCommand->AddBarrier(targetRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pCommand->GetCommandList()->Close();
        ID3D12CommandList* ppCommandLists[] = {m_pCommand->GetCommandList()};
        m_pDevice->GetDirectQueue()->ExecuteCommandLists(1, ppCommandLists);
        m_pDevice->WaitForIdle();

        SaveTexToLocal(L"Integrate_SSS_NDF_LUT.png",
                       DXGI_FORMAT_R16_FLOAT,
                       m_pDevice->GetDirectQueue(),
                       targetRT->GetResource());

        m_pCommand->Reset();
    }

    void BakePass::DoSHCoefficients()
    {
        if (m_bIsBakeSHCoefficients)
        {
            return;
        }
        auto& skyboxTex = RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().skyboxTex;
        if (!TextureManager::GetInstance().GetTexture(skyboxTex)->GetIsReady())
            return;
        DoCalcTempSHCoefficients();
        DoCalcSHCoefficients();
        m_bIsBakeSHCoefficients = true;
    }

    void BakePass::DoCalcTempSHCoefficients()
    {
        auto passID = CS_TEMP_SH_Coefficients;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        auto targetRT = m_pSHCoefficientsTempBuffer;
        auto& skyboxTex = RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().skyboxTex;
        m_pCommand->AddBarrier(*targetRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_SHCoefficientsTempBufferIndex,
                                 targetRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_SkyboxSize,
                                   GetScreenSize(skyboxTex.GetWidth(), skyboxTex.GetHeight()),
                                   passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_SHCoefficientsTempCount,
                                   m_SHCoefficientsTempCount,
                                   passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(skyboxTex.GetWidth(), threadGroupSize.x),
                                 CeilDivide(skyboxTex.GetHeight(), threadGroupSize.y),
                                 6);
            m_pCommand->AddUAVBarrier(targetRT, false);
        }
        m_pCommand->AddBarrier(*targetRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("Bake/") + passName).c_str());
    }

    void BakePass::DoCalcSHCoefficients()
    {
        auto passID = CS_SH_Coefficients;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        auto targetRT = m_GIData.pSHCoefficientsBuffer;
        m_pCommand->AddBarrier(*targetRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_SHCoefficientsBufferIndex,
                                 targetRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_SHCoefficientsTempBufferIndex,
                                 m_pSHCoefficientsTempBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_SHCoefficientsTempCount,
                                   m_SHCoefficientsTempCount,
                                   passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->Dispatch(1, 1, 1);
            m_pCommand->AddUAVBarrier(targetRT, false);
        }
        m_pCommand->AddBarrier(*targetRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("Bake/") + passName).c_str());
    }


}