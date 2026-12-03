#include "stdafx.h"
#include "../public/ClassicShadowTechnique.h"

#include "Editor/public/UserData.h"
#include "Programs/public/PIXHelper.h"
#include "Programs/public/RenderHelper.h"
#include "Programs/public/SobolSequenceGenerator.h"
#include "Runtime/Engine/public/FrameContext.h"

#include "Runtime/Core/public/DX12Device.h"
#include "Runtime/Core/public/DX12GraphicsContext.h"
#include "Runtime/Core/public/DX12Shader.h"

#include "Runtime/RenderCore/public/BufferManager.h"
#include "Runtime/RenderCore/public/DX12Camera.h"
#include "Runtime/RenderCore/public/DX12Light.h"
#include "Runtime/RenderCore/public/DX12Shadow.h"
#include "Runtime/RenderCore/public/LightManager.h"
#include "Runtime/RenderCore/public/Material.h"
#include "Runtime/RenderCore/public/MeshRenderer.h"
#include "Runtime/RenderCore/public/PSOManager.h"
#include "Runtime/RenderCore/public/RenderItem.h"
#include "Runtime/RenderCore/public/RenderPassResourceManager.h"
#include "Runtime/RenderCore/public/RenderTexture.h"
#include "Runtime/RenderCore/public/SceneManager.h"
#include "Runtime/RenderCore/public/ShaderVariantManager.h"
#include "Runtime/Resource/Model/public/ModelManager.h"

namespace ElysiaRenderer
{
    using namespace ElysiaCore;
    using namespace ElysiaHelper;

    ClassicShadowTechnique::ClassicShadowTechnique()
    {
        m_meshDatas.reserve(Max_RenderItem_Count);
        m_indirectCommands.reserve(Max_RenderItem_Count);
    }

    ClassicShadowTechnique::~ClassicShadowTechnique()
    {
        Deactivate();
    }

    void ClassicShadowTechnique::Activate(DX12Device* pDevice)
    {
        assert(pDevice != nullptr);
        m_pDevice = pDevice;

        if (!m_pIndirectDataBuffer)
        {
            m_pIndirectDataBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"Shadow Indirect Buffer",
                .stride = sizeof(IndirectCommand),
                .size = sizeof(IndirectCommand) * Max_RenderItem_Count,
                .viewFlags = GPUResourceFlags::SRV,
                .accessFlags = BufferAccessFlags::HostWritable,
                .isRawAccess = true,
                .InitData = nullptr,
                .isAccelerationStructure = false,
                .isIndirectBuffer = true
            });
        }

        if (m_sobolSequences.empty())
        {
            m_sobolSequences = Create2DSobolSqeuence(64);
        }

        if (!m_pDepthMaterial)
        {
            std::vector<ShaderPass> depthPasses =
            {
                ShaderPass
                {
                    .Name = "Shadow Cast Pass",
                    .FilePath = L"Shaders\\public\\Shadow.hlsl",
                }
            };
            m_pDepthMaterial = std::make_unique<Material>(m_pDevice, depthPasses);
            m_shadowCastPassID = m_pDepthMaterial->FindPassIndex("Shadow Cast Pass");
        }

        if (!m_pProjectionMaterial)
        {
            std::vector<ShaderPass> projectionPasses =
            {
                ShaderPass
                {
                    .Name = "SHADOW_PROJECTION_PASS",
                    .FilePath = L"Shaders\\public\\CS_ScreenSpaceShadow.hlsl",
                    .IsComputeShader = true,
                    .ComputeEntryPoint = L"ScreenSpaceShadow",
                }
            };
            m_pProjectionMaterial = std::make_unique<Material>(m_pDevice, projectionPasses);
            m_shadowProjectionPassID = 0;
        }

        if (DX12DirectionLight* pMainLight = LightManager::GetInstance().GetMainLight())
        {
            pMainLight->CreateMainShadow(12.f, DXGI_FORMAT_D32_FLOAT_S8X24_UINT);
        }

        UpdatePipeline();
    }

    void ClassicShadowTechnique::Deactivate()
    {
        m_cachedTopologyVersion = 0;
        m_cachedTransformVersion = 0;
        m_cachedMaterialVersion = 0;
        m_cachedItemCount = 0;
        m_cachedCommandCount = 0;
        m_cachedMeshDataHeapIndex = UINT_MAX;

        m_pCommandSignature.Reset();
        m_pMeshDataBuffer.reset();
        m_pIndirectDataBuffer.reset();
        m_pDepthMaterial.reset();
        m_pProjectionMaterial.reset();
        m_shadowCastPassID = -1;

        if (DX12DirectionLight* pMainLight = LightManager::GetInstance().GetMainLight())
        {
            pMainLight->DestroyMainShadow();
        }
    }

    void ClassicShadowTechnique::OnSettingsChanged()
    {
        if (DX12DirectionLight* pMainLight = LightManager::GetInstance().GetMainLight())
        {
            pMainLight->CreateMainShadow(12.f, DXGI_FORMAT_D32_FLOAT_S8X24_UINT);
        }
        UpdatePipeline();
    }

    std::vector<std::wstring> ClassicShadowTechnique::BuildActiveKeywords() const
    {
        std::vector<std::wstring> enableKeywords;
        const auto& shadowParam = UserData::GetInstance().shadowParameter;

        switch (shadowParam.shadowQuality)
        {
        case ShadowQuality::Low:
            enableKeywords.emplace_back(L"SHADOW_QUALITY_LOW");
            break;
        case ShadowQuality::Middle:
            enableKeywords.emplace_back(L"SHADOW_QUALITY_MIDDLE");
            break;
        case ShadowQuality::High:
            enableKeywords.emplace_back(L"SHADOW_QUALITY_HIGH");
            break;
        case ShadowQuality::VeryHigh:
            enableKeywords.emplace_back(L"SHADOW_QUALITY_VERYHIGH");
            break;
        }

        switch (shadowParam.shadowType)
        {
        case ShadowType::Hard:
            enableKeywords.emplace_back(L"HARD_SHADOW");
            break;
        case ShadowType::Soft:
            enableKeywords.emplace_back(L"SOFT_SHADOW");
            break;
        }

        return enableKeywords;
    }

    void ClassicShadowTechnique::UpdatePipeline()
    {
        if (!m_pDevice)
            return;

        const std::vector<std::wstring> enableKeywords = BuildActiveKeywords();

        // 1. Depth rasterization pass (Shadow.hlsl)
        RenderTexture* pShadowRT = LightManager::GetInstance().GetMainShadowRT();
        if (m_pDepthMaterial && m_shadowCastPassID >= 0 && pShadowRT != nullptr)
        {
            auto& passData = m_pDepthMaterial->GetPassData(m_shadowCastPassID);
            auto* variantManager = passData.pShader->GetVariantManager();
            passData.pCurrVariantData = &variantManager->GetOrCompileVariantByNames(enableKeywords);

            RenderTargetDesc rtDesc = CreateDefaultRenderTargetDesc();
            rtDesc.m_numRenderTargets = 0;
            rtDesc.m_depthStencilFormat = pShadowRT->GetFormat();
            passData.pPipelineStateObject = PSOManager::GetInstance().GetGraphicsPipelineState(
                m_pDevice,
                m_pDepthMaterial.get(),
                m_shadowCastPassID,
                rtDesc);

            if (!m_pCommandSignature)
            {
                D3D12_INDIRECT_ARGUMENT_DESC args[4] = {};
                args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
                args[0].Constant.RootParameterIndex = PER_MATERIAL_SPACE - 1;
                args[0].Constant.DestOffsetIn32BitValues = 0;
                args[0].Constant.Num32BitValuesToSet = 2;

                args[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_VERTEX_BUFFER_VIEW;
                args[1].VertexBuffer.Slot = 0;

                args[2].Type = D3D12_INDIRECT_ARGUMENT_TYPE_INDEX_BUFFER_VIEW;

                args[3].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;

                D3D12_COMMAND_SIGNATURE_DESC desc = {};
                desc.ByteStride = sizeof(IndirectCommand);
                desc.NumArgumentDescs = 4;
                desc.pArgumentDescs = args;

                m_pDevice->GetDevice()->CreateCommandSignature(
                    &desc,
                    passData.pRootSignature->GetSignature().Get(),
                    IID_PPV_ARGS(&m_pCommandSignature));
            }
        }

        // 2. Screen-space projection pass (CS_ScreenSpaceShadow.hlsl : ScreenSpaceShadow)
        if (m_pProjectionMaterial)
        {
            auto& passData = m_pProjectionMaterial->GetPassData(m_shadowProjectionPassID);
            auto* variantManager = passData.pShader->GetVariantManager();
            passData.pCurrVariantData = &variantManager->GetOrCompileVariantByNames(enableKeywords);
            passData.pPipelineStateObject = PSOManager::GetInstance().GetComputePipelineState(
                m_pDevice,
                m_pProjectionMaterial.get(),
                m_shadowProjectionPassID);
        }
    }

    void ClassicShadowTechnique::Execute(ShadowEvalContext& ctx)
    {
        if (!ctx.pShadowMaskRT || !ctx.pCommand)
            return;

        RenderTexture* pShadowRT = LightManager::GetInstance().GetMainShadowRT();
        DX12Shadow* pMainShadow = LightManager::GetInstance().GetMainShadow();
        if (!pShadowRT || !pMainShadow || !ctx.pRenderList || ctx.pRenderList->empty())
        {
            if (ctx.clearShadowMaskToLit)
                ctx.clearShadowMaskToLit(ctx.pShadowMaskRT);
            return;
        }

        UploadSceneData(*ctx.pRenderList);
        if (!m_pMeshDataBuffer || m_cachedCommandCount == 0)
        {
            if (ctx.clearShadowMaskToLit)
                ctx.clearShadowMaskToLit(ctx.pShadowMaskRT);
            return;
        }

        DrawShadowMap(ctx);
        ProjectShadowMask(ctx);
    }

    RenderTexture* ClassicShadowTechnique::GetDebugShadowMapRT() const
    {
        return LightManager::GetInstance().GetMainShadowRT();
    }

    void ClassicShadowTechnique::DrawShadowMap(ShadowEvalContext& ctx)
    {
        if (!m_pDepthMaterial || m_shadowCastPassID < 0 || !m_pIndirectDataBuffer || !m_pCommandSignature)
            return;

        auto& passData = m_pDepthMaterial->GetPassData(m_shadowCastPassID);
        const char* passName = passData.Name.c_str();
        PIXHelper pix(ctx.pCommand->GetCommandList(), passName);

        RenderTexture* pShadowRT = LightManager::GetInstance().GetMainShadowRT();
        DX12Shadow* pMainShadow = LightManager::GetInstance().GetMainShadow();
        if (!pShadowRT || !pMainShadow)
            return;

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        pipelineStateData.m_renderTargets = {};
        pipelineStateData.m_depthStencilTarget = pShadowRT->GetTexture();
        ctx.pCommand->SetPipeline(pipelineStateData);
        ctx.bindSpaceResource(m_pDepthMaterial.get(), passData, PER_FRAME_SPACE);

        ctx.pCommand->AddBarrier(pShadowRT, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        ctx.pCommand->ClearDepthStencilTarget(pShadowRT, 1.f, 0);
        ctx.pCommand->SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx.pCommand->SetViewport(pMainShadow->GetViewport());
        ctx.pCommand->SetScissorRect(pMainShadow->GetScissorRect());

        const auto& shadowParam = UserData::GetInstance().shadowParameter;
        m_pDepthMaterial->SetFloat(DepthShaderIDs::shadowNearZ, pMainShadow->GetNearZ());
        m_pDepthMaterial->SetFloat(DepthShaderIDs::shadowFarZ, pMainShadow->GetFarZ());
        m_pDepthMaterial->SetFloat(DepthShaderIDs::shadowDepthBias, shadowParam.shadowDepthBias / 100.f);
        m_pDepthMaterial->SetFloat(DepthShaderIDs::shadowSlopeDepthBias, shadowParam.shadowSlopeDepthBias / 100.f);
        m_pDepthMaterial->SetFloat(DepthShaderIDs::shadowMaxSlopeDepthBias, shadowParam.shadowMaxSlopeDepthBias / 100.f);
        m_pDepthMaterial->SetVector2Array(DepthShaderIDs::g_sobolSequence, m_sobolSequences);
        ctx.bindSpaceResource(m_pDepthMaterial.get(), passData, PER_PASS_SPACE);

        ctx.pCommand->GetCommandList()->ExecuteIndirect(
            m_pCommandSignature.Get(),
            m_cachedCommandCount,
            m_pIndirectDataBuffer->GetResource().Get(),
            0,
            nullptr,
            0);

        ctx.pCommand->AddBarrier(pShadowRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        if (ctx.pGPUTimer)
        {
            ctx.pGPUTimer->GetTimeStamp(ctx.pCommand->GetCommandList(),
                                        (std::string("Shadow/") + passName).c_str());
        }
    }

    void ClassicShadowTechnique::ProjectShadowMask(ShadowEvalContext& ctx)
    {
        if (!m_pProjectionMaterial || !ctx.pCamera)
            return;

        auto& passData = m_pProjectionMaterial->GetPassData(m_shadowProjectionPassID);
        const char* passName = passData.Name.c_str();
        PIXHelper pix(ctx.pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        ctx.pCommand->SetPipeline(pipelineStateData);
        ctx.bindSpaceResource(m_pProjectionMaterial.get(), passData, PER_FRAME_SPACE);

        RenderTexture* pWriteRT = ctx.pShadowMaskRT;
        ctx.pCommand->AddBarrier(pWriteRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            const Matrix viewMat = ctx.pCamera->GetViewMat();
            const Matrix projMat = ctx.pCamera->GetProjMat();
            const Matrix viewProjMat = viewMat * projMat;

            m_pProjectionMaterial->SetMatrix(ProjectionShaderIDs::viewMatrix, viewMat, m_shadowProjectionPassID);
            m_pProjectionMaterial->SetMatrix(ProjectionShaderIDs::viewMatrix_I, viewMat.Invert(), m_shadowProjectionPassID);
            m_pProjectionMaterial->SetMatrix(ProjectionShaderIDs::projMatrix, projMat, m_shadowProjectionPassID);
            m_pProjectionMaterial->SetMatrix(ProjectionShaderIDs::projMatrix_I, projMat.Invert(), m_shadowProjectionPassID);
            m_pProjectionMaterial->SetMatrix(ProjectionShaderIDs::viewProjMatrix, viewProjMat, m_shadowProjectionPassID);
            m_pProjectionMaterial->SetMatrix(ProjectionShaderIDs::viewProjMatrix_I, viewProjMat.Invert(), m_shadowProjectionPassID);

            m_pProjectionMaterial->SetUINT(ProjectionShaderIDs::g_ShadowMaskTexIndex,
                                           pWriteRT->GetUAVResourceHeapIndex(),
                                           m_shadowProjectionPassID);
            m_pProjectionMaterial->SetFloat4(ProjectionShaderIDs::g_ShadowMaskTexSize,
                                             GetScreenSize(ctx.shadowMaskWidth, ctx.shadowMaskHeight),
                                             m_shadowProjectionPassID);
            m_pProjectionMaterial->SetVector2Array(ProjectionShaderIDs::g_SobolSequence,
                                                   m_sobolSequences,
                                                   m_shadowProjectionPassID);
            m_pProjectionMaterial->SetUINT(
                ProjectionShaderIDs::g_SobolNoiseTexIndex,
                RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().sobolNoiseTex->GetSRVResourceHeapIndex(),
                m_shadowProjectionPassID);
            m_pProjectionMaterial->SetFloat(
                ProjectionShaderIDs::g_ScatterRadius,
                UserData::GetInstance().subsurfaceScatterParameter.ScatterRadius,
                m_shadowProjectionPassID);

            ctx.bindSpaceResource(m_pProjectionMaterial.get(), passData, PER_PASS_SPACE);

            const auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            ctx.pCommand->Dispatch(CeilDivide(ctx.shadowMaskWidth, threadGroupSize.x),
                                   CeilDivide(ctx.shadowMaskHeight, threadGroupSize.y),
                                   threadGroupSize.z);
            ctx.pCommand->AddUAVBarrier(pWriteRT, false);
        }
        ctx.pCommand->AddBarrier(pWriteRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        if (RenderTexture* pShadowRT = LightManager::GetInstance().GetMainShadowRT())
        {
            ctx.pCommand->AddBarrier(pShadowRT, D3D12_RESOURCE_STATE_DEPTH_READ);
        }

        if (ctx.pGPUTimer)
        {
            ctx.pGPUTimer->GetTimeStamp(ctx.pCommand->GetCommandList(),
                                        (std::string("Shadow/") + passName).c_str());
        }
    }

    void ClassicShadowTechnique::UploadSceneData(const std::vector<RenderItem>& renderItems)
    {
        const UINT itemCount = static_cast<UINT>(
            std::min(renderItems.size(), static_cast<size_t>(Max_RenderItem_Count)));
        if (itemCount == 0)
        {
            m_cachedCommandCount = 0;
            return;
        }

        if (!m_pMeshDataBuffer)
        {
            const UINT bufferSize = static_cast<UINT>(Max_RenderItem_Count * sizeof(MeshData));
            m_pMeshDataBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"Shadow Mesh Data Buffer",
                .stride = sizeof(MeshData),
                .size = bufferSize,
                .viewFlags = GPUResourceFlags::SRV,
                .accessFlags = BufferAccessFlags::HostWritable,
                .isRawAccess = false,
            });
        }
        if (!m_pMeshDataBuffer || !m_pIndirectDataBuffer)
            return;

        const auto& scene = SceneManager::GetInstance();
        const uint64_t topologyVersion = scene.GetTopologyVersion();
        const uint64_t transformVersion = scene.GetTransformVersion();
        const uint64_t materialVersion = scene.GetMaterialVersion();
        const UINT meshDataBufferIndex = m_pMeshDataBuffer->GetResourceHeapIndex();

        const bool needIndirectUpload = (m_cachedTopologyVersion != topologyVersion) ||
                                        (m_cachedItemCount != itemCount) ||
                                        (m_cachedMeshDataHeapIndex != meshDataBufferIndex) ||
                                        (m_cachedCommandCount == 0);
        const bool needMeshUpload = needIndirectUpload ||
                                    (m_cachedTransformVersion != transformVersion) ||
                                    (m_cachedMaterialVersion != materialVersion);

        if (!needMeshUpload)
            return;

        m_meshDatas.clear();
        if (needIndirectUpload)
            m_indirectCommands.clear();

        for (UINT i = 0; i < itemCount; ++i)
        {
            const auto& renderItem = renderItems[i];
            const auto& materialData = renderItem.GetMaterial();
            const auto& textureIndices = renderItem.textureIndices;
            m_meshDatas.emplace_back(MeshData
            {
                .world_M = renderItem.worldMatrix,
                .opacity = materialData.opacity,
                .cutoff = materialData.alphaCutoff,
                .baseColorTexIndex = textureIndices.Albedo,
                .vertexOffset = renderItem.baseVertex,
                .indexOffset = renderItem.startIndex,
                .pad = UINT3(0, 0, 0)
            });

            if (needIndirectUpload)
            {
                IndirectCommand indirectCommand{};
                indirectCommand.pushConstants =
                {
                    .meshDataBufferIndex = meshDataBufferIndex,
                    .meshDataIndex = i
                };
                if (renderItem.pAssociatedEntity && renderItem.pAssociatedEntity->pMeshRenderer &&
                    renderItem.pAssociatedEntity->pMeshRenderer->m_pModel)
                {
                    const auto& model = *renderItem.pAssociatedEntity->pMeshRenderer->m_pModel;
                    indirectCommand.vertexBufferView = model.vertexBufferView;
                    indirectCommand.indexBufferView = model.indexBufferView;
                }
                indirectCommand.drawArguments = D3D12_DRAW_INDEXED_ARGUMENTS
                {
                    .IndexCountPerInstance = renderItem.indexCount,
                    .InstanceCount = 1,
                    .StartIndexLocation = renderItem.startIndex,
                    .BaseVertexLocation = static_cast<INT>(renderItem.baseVertex),
                    .StartInstanceLocation = 0,
                };
                m_indirectCommands.emplace_back(indirectCommand);
            }
        }

        memcpy(m_pMeshDataBuffer->GetMappedBuffer(),
               m_meshDatas.data(),
               m_meshDatas.size() * sizeof(MeshData));

        if (needIndirectUpload)
        {
            const UINT maxCommands = static_cast<UINT>(
                m_pIndirectDataBuffer->GetResourceDesc().Width / sizeof(IndirectCommand));
            const UINT commandCount = std::min(itemCount, maxCommands);
            memcpy(m_pIndirectDataBuffer->GetMappedBuffer(),
                   m_indirectCommands.data(),
                   static_cast<size_t>(commandCount) * sizeof(IndirectCommand));
            m_cachedCommandCount = commandCount;
            m_cachedMeshDataHeapIndex = meshDataBufferIndex;
        }

        m_cachedTopologyVersion = topologyVersion;
        m_cachedTransformVersion = transformVersion;
        m_cachedMaterialVersion = materialVersion;
        m_cachedItemCount = itemCount;
    }
}
