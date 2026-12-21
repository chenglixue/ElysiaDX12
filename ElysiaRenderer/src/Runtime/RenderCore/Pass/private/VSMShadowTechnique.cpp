#include "stdafx.h"
#include "../public/VSMShadowTechnique.h"
#include "../public/GBufferPass.h"

#include <algorithm>
#include <cstdio>

#include "Editor/public/UserData.h"
#include "Programs/public/Common.h"
#include "Programs/public/PIXHelper.h"
#include "Runtime/Core/public/DX12Device.h"
#include "Runtime/Core/public/DX12GraphicsContext.h"
#include "Runtime/Core/public/DX12Shader.h"
#include "Runtime/Core/public/PipelineStateUtility.h"
#include "Runtime/Engine/public/FrameContext.h"
#include "Runtime/RenderCore/public/BufferManager.h"
#include "Runtime/RenderCore/public/DX12Camera.h"
#include "Runtime/RenderCore/public/DX12Light.h"
#include "Runtime/RenderCore/public/LightManager.h"
#include "Runtime/RenderCore/public/Material.h"
#include "Runtime/RenderCore/public/MeshRenderer.h"
#include "Runtime/RenderCore/public/PSOManager.h"
#include "Runtime/RenderCore/public/RenderItem.h"
#include "Runtime/RenderCore/public/RenderTargetManager.h"
#include "Runtime/RenderCore/public/RenderTexture.h"
#include "Runtime/RenderCore/public/SceneManager.h"
#include "Runtime/RenderCore/public/ShaderVariantManager.h"
#include "Runtime/Resource/Model/public/ModelManager.h"

namespace ElysiaRenderer
{
    using namespace ElysiaHelper;

    static constexpr int CLEAR_TABLE_GROUP_SIZE = 8;
    static constexpr int MARK_PAGE_GROUP_SIZE = 8;
    static constexpr int ALLOCATE_PAGE_GROUP_SIZE = 8;
    static constexpr int CLEAR_PHYSICAL_PAGES_GROUP_SIZE = 16;
    static constexpr int PROJECT_SHADOW_GROUP_SIZE = 8;

    VSMShadowTechnique::VSMShadowTechnique()
    {
        m_meshDatas.reserve(Max_RenderItem_Count);
        m_indirectCommands.reserve(Max_RenderItem_Count);
    }

    VSMShadowTechnique::~VSMShadowTechnique()
    {
        Deactivate();
    }

    void VSMShadowTechnique::Activate(ElysiaCore::DX12Device* pDevice)
    {
        assert(pDevice != nullptr);
        m_pDevice = pDevice;

        if (!m_pIndirectDataBuffer)
        {
            m_pIndirectDataBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"VSM Shadow Indirect Buffer",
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

        std::vector<ElysiaCore::ShaderPass> shaderPasses(std::begin(PassData), std::end(PassData));
        shaderPasses[CLEAR_TABLE_PASS].Environment.SetDefine(L"CLEAR_TABLE_GROUP_SIZE", CLEAR_TABLE_GROUP_SIZE);
        shaderPasses[MARK_PAGE_PASS].Environment.SetDefine(L"MARK_PAGE_GROUP_SIZE", MARK_PAGE_GROUP_SIZE);
        shaderPasses[ALLOCATE_PAGE_PASS].Environment.SetDefine(L"ALLOCATE_PAGE_GROUP_SIZE", ALLOCATE_PAGE_GROUP_SIZE);
        shaderPasses[CLEAR_PHYSICAL_PAGES_PASS].Environment.SetDefine(L"CLEAR_PHYSICAL_PAGES_GROUP_SIZE",
                                                                      CLEAR_PHYSICAL_PAGES_GROUP_SIZE);
        shaderPasses[PROJECT_SHADOW_PASS].Environment.
                                          SetDefine(L"PROJECT_SHADOW_GROUP_SIZE", PROJECT_SHADOW_GROUP_SIZE);
        shaderPasses[VISUALIZE_PASS].Environment.SetDefine(L"VSM_VISUALIZE_GROUP_SIZE", 8);
        m_pMaterial = std::make_unique<Material>(m_pDevice, shaderPasses);

        AllocateResources();
        UpdatePipeline();
    }

    void VSMShadowTechnique::Deactivate()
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
        m_meshDatas.clear();
        m_indirectCommands.clear();

        ReleaseVisualizeRT();
        ReleaseResources();
        m_pMaterial.reset();
        m_pDevice = nullptr;
    }

    RenderTexture* VSMShadowTechnique::GetDebugVisualizeRT() const
    {
        return (m_pVisualizeRT && m_pVisualizeRT->GetTexture()) ? m_pVisualizeRT : nullptr;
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

            if (PassData[i].IsComputeShader)
            {
                passData.pPipelineStateObject = PSOManager::GetInstance().GetComputePipelineState(
                    m_pDevice,
                    m_pMaterial.get(),
                    passID);
            }
            else
            {
                RenderTargetDesc rtDesc = CreateDefaultRenderTargetDesc();
                rtDesc.m_numRenderTargets = 0;
                rtDesc.m_depthStencilFormat = DXGI_FORMAT_UNKNOWN;
                passData.pPipelineStateObject = PSOManager::GetInstance().GetGraphicsPipelineState(
                    m_pDevice,
                    m_pMaterial.get(),
                    passID,
                    rtDesc);

                if (!m_pCommandSignature && passData.pRootSignature)
                {
                    D3D12_INDIRECT_ARGUMENT_DESC args[4] = {};
                    args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
                    args[0].Constant.RootParameterIndex =
                        passData.resourceMapping.m_PushConstantMappings[PER_MATERIAL_SPACE].value_or(
                            PER_MATERIAL_SPACE - 1);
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

        for (UINT i = 0; i < ElysiaHelper::NUM_FRAMES_IN_FLIGHT; ++i)
        {
            m_cascadeBuffers[i] =
                BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
                {
                    .name = L"VSM Cascade Buffer " + std::to_wstring(i),
                    .stride = sizeof(VSMCascadeData),
                    .size = static_cast<UINT64>(kVSMMaxClipmapCount) * sizeof(VSMCascadeData),
                    .viewFlags = GPUResourceFlags::SRV,
                    .accessFlags = BufferAccessFlags::HostWritable,
                    .isRawAccess = false,
                });
        }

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
        for (auto& buffer : m_cascadeBuffers)
        {
            buffer.reset();
        }
        m_pAllocCounterBuffer.reset();
        m_cascades.clear();
    }

    void VSMShadowTechnique::ReleaseVisualizeRT()
    {
        if (m_pVisualizeRT)
        {
            RenderTargetManager::GetInstance().DestroyRenderTexture(kVisualizeRTName);
            m_pVisualizeRT = nullptr;
            m_visualizeWidth = m_visualizeHeight = 0;
        }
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

    void VSMShadowTechnique::UploadSceneData(const std::vector<RenderItem>& renderItems)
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
                .name = L"VSM Shadow Mesh Data Buffer",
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

    void VSMShadowTechnique::Execute(ShadowEvalContext& ctx)
    {
        if (!ctx.pShadowMaskRT || !ctx.pCommand)
            return;

        PIXHelper pix(ctx.pCommand->GetCommandList(), "VSM Shadow");

        const UINT frameID = m_pDevice->GetFrameID();
        m_pCascadeBuffer = m_cascadeBuffers[frameID];

        auto* pMainLight = LightManager::GetInstance().GetMainLight();
        if (ctx.pCamera == nullptr || pMainLight == nullptr ||
            !m_pMaterial || !ctx.bindSpaceResource || !m_pPageRequestRT || !m_pPageTableRT || !m_pAllocCounterBuffer)
        {
            if (ctx.clearShadowMaskToLit)
                ctx.clearShadowMaskToLit(ctx.pShadowMaskRT);
            return;
        }

        UpdateClipmaps(*ctx.pCamera, *pMainLight);
        ClearTable(ctx);
        MarkPage(ctx);
        AllocatePage(ctx);
        ClearPhysicalPages(ctx);
        DepthWrite(ctx);
        ProjectShadow(ctx);
        Visualize(ctx);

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

        material->SetUINT(ShaderIDs::g_ClipmapCount, clipmapCount, passID);
        material->SetUINT(ShaderIDs::g_DimPages, dimPages, passID);
        material->SetUINT(ShaderIDs::g_PageRequestUAV, m_pPageRequestRT->GetUAVResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_PageTableUAV, m_pPageTableRT->GetUAVResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_AllocCounterUAV, m_pAllocCounterBuffer->GetUAVResourceHeapIndex(), passID);
        ctx.bindSpaceResource(m_pMaterial.get(), passData, PER_PASS_SPACE);

        const auto groupSize = passData.GetKernelThreadGroupSizes();
        ctx.pCommand->Dispatch2D(dimPages, dimPages * clipmapCount, groupSize.x, groupSize.y);

        command->AddUAVBarrier(m_pPageRequestRT, false);
        command->AddUAVBarrier(m_pPageTableRT, false);
        command->AddUAVBarrier(m_pAllocCounterBuffer);

        if (ctx.pGPUTimer)
            ctx.pGPUTimer->GetTimeStamp(ctx.pCommand->GetCommandList(), (std::string("Shadow/VSM") + passName).c_str());
    }

    void VSMShadowTechnique::MarkPage(ShadowEvalContext& ctx)
    {
        if (!m_pMaterial || !ctx.bindSpaceResource || !m_pPageRequestRT || !m_pCascadeBuffer ||
            ctx.shadowMaskWidth == 0 || ctx.shadowMaskHeight == 0)
            return;

        auto* command = ctx.pCommand;
        auto* material = m_pMaterial.get();
        auto passID = MARK_PAGE_PASS;

        const UINT dimPages = m_virtualShadowMap.DimPages;
        const UINT clipmapCount = m_virtualShadowMap.ClipmapCount;
        const int firstLevel = m_virtualShadowMap.FirstLevel;
        const auto& vsmParam = UserData::GetInstance().vsmParameter;

        auto& passData = material->GetPassData(passID);
        const char* passName = passData.Name.c_str();
        PIXHelper pix(command->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        command->SetPipeline(pipelineStateData);
        ctx.bindSpaceResource(material, passData, PER_FRAME_SPACE);

        if (auto* gBuffer3 = RenderTargetManager::GetInstance().GetRenderTexture(
            RenderResource::GetInstance().GetPropertyName(GBufferPass::RenderTextureIDs::GBuffer3ID)))
        {
            command->AddBarrier(gBuffer3,
                                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                false);
        }
        command->AddBarrier(m_pPageRequestRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, true);

        material->SetMatrix(ShaderIDs::g_CurrJitterViewProjInv, GBufferPass::TAAData::Curr_Jitter_ViewProj_I, passID);
        material->SetFloat4(ShaderIDs::g_ScreenSize, GetScreenSize(ctx.shadowMaskWidth, ctx.shadowMaskHeight), passID);
        material->SetUINT(ShaderIDs::g_ClipmapCount, clipmapCount, passID);
        material->SetUINT(ShaderIDs::g_DimPages, dimPages, passID);
        material->SetInt(ShaderIDs::g_FirstLevel, firstLevel, passID);
        material->SetFloat(ShaderIDs::g_ResolutionLodBias, vsmParam.resolutionLodBias, passID);
        material->SetFloat(ShaderIDs::g_NormalBiasTexels, vsmParam.normalBiasTexels, passID);
        material->SetUINT(ShaderIDs::g_CascadeBufferSRV, m_pCascadeBuffer->GetResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_PageRequestUAV, m_pPageRequestRT->GetUAVResourceHeapIndex(), passID);
        ctx.bindSpaceResource(material, passData, PER_PASS_SPACE);

        const auto groupSize = passData.GetKernelThreadGroupSizes();
        command->Dispatch2D(ctx.shadowMaskWidth, ctx.shadowMaskHeight, groupSize.x, groupSize.y);
        command->AddUAVBarrier(m_pPageRequestRT);

        if (ctx.pGPUTimer)
            ctx.pGPUTimer->GetTimeStamp(command->GetCommandList(), (std::string("Shadow/VSM") + passName).c_str());
    }

    void VSMShadowTechnique::AllocatePage(ShadowEvalContext& ctx)
    {
        if (!m_pMaterial || !ctx.bindSpaceResource || !m_pPageRequestRT || !m_pPageTableRT || !m_pAllocCounterBuffer)
            return;

        const UINT dimPages = m_virtualShadowMap.DimPages;
        const UINT clipmapCount = m_virtualShadowMap.ClipmapCount;
        if (dimPages == 0 || clipmapCount == 0)
            return;

        auto* command = ctx.pCommand;
        auto* material = m_pMaterial.get();
        auto passID = ALLOCATE_PAGE_PASS;

        auto& passData = material->GetPassData(passID);
        const char* passName = passData.Name.c_str();
        PIXHelper pix(command->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        command->SetPipeline(pipelineStateData);
        ctx.bindSpaceResource(material, passData, PER_FRAME_SPACE);

        command->AddBarrier(m_pPageRequestRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        command->AddBarrier(m_pPageTableRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        command->AddBarrier(m_pAllocCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        material->SetUINT(ShaderIDs::g_ClipmapCount, clipmapCount, passID);
        material->SetUINT(ShaderIDs::g_DimPages, dimPages, passID);
        material->SetUINT(ShaderIDs::g_PhysPoolPagesX, m_virtualShadowMap.PhysPoolPagesPerAxis, passID);
        material->SetUINT(ShaderIDs::g_MaxPhysPages, m_virtualShadowMap.MaxPhysicalPages, passID);
        material->SetUINT(ShaderIDs::g_PageRequestSRV, m_pPageRequestRT->GetSRVResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_PageTableUAV, m_pPageTableRT->GetUAVResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_AllocCounterUAV, m_pAllocCounterBuffer->GetUAVResourceHeapIndex(), passID);
        ctx.bindSpaceResource(material, passData, PER_PASS_SPACE);

        const auto groupSize = passData.GetKernelThreadGroupSizes();
        command->Dispatch2D(dimPages, dimPages * clipmapCount, groupSize.x, groupSize.y);

        command->AddUAVBarrier(m_pPageTableRT, false);
        command->AddUAVBarrier(m_pAllocCounterBuffer);

        if (ctx.pGPUTimer)
            ctx.pGPUTimer->GetTimeStamp(command->GetCommandList(), (std::string("Shadow/VSM") + passName).c_str());
    }

    void VSMShadowTechnique::ClearPhysicalPages(ShadowEvalContext& ctx)
    {
        if (!m_pMaterial || !ctx.bindSpaceResource || !m_pAllocCounterBuffer || !m_pPhysicalPoolRT)
            return;

        const UINT physPoolPagesX = m_virtualShadowMap.PhysPoolPagesPerAxis;
        const UINT maxPhysPages = m_virtualShadowMap.MaxPhysicalPages;
        if (physPoolPagesX == 0 || maxPhysPages == 0)
            return;

        auto* command = ctx.pCommand;
        auto* material = m_pMaterial.get();
        auto passID = CLEAR_PHYSICAL_PAGES_PASS;

        auto& passData = material->GetPassData(passID);
        const char* passName = passData.Name.c_str();
        PIXHelper pix(command->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        command->SetPipeline(pipelineStateData);
        ctx.bindSpaceResource(material, passData, PER_FRAME_SPACE);

        command->AddBarrier(m_pAllocCounterBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        command->AddBarrier(m_pPhysicalPoolRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        material->SetUINT(ShaderIDs::g_PhysPoolPagesX, physPoolPagesX, passID);
        material->SetUINT(ShaderIDs::g_MaxPhysPages, maxPhysPages, passID);
        material->SetUINT(ShaderIDs::g_AllocCounterSRV, m_pAllocCounterBuffer->GetResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_PhysicalPoolUAV, m_pPhysicalPoolRT->GetUAVResourceHeapIndex(), passID);
        ctx.bindSpaceResource(material, passData, PER_PASS_SPACE);

        command->Dispatch(maxPhysPages, 1u, 1u);

        command->AddUAVBarrier(m_pPhysicalPoolRT);

        if (ctx.pGPUTimer)
            ctx.pGPUTimer->GetTimeStamp(command->GetCommandList(), (std::string("Shadow/VSM") + passName).c_str());
    }

    void VSMShadowTechnique::DepthWrite(ShadowEvalContext& ctx)
    {
        if (!m_pMaterial || !ctx.bindSpaceResource || !ctx.pRenderList || ctx.pRenderList->empty() ||
            !m_pIndirectDataBuffer || !m_pCommandSignature || !m_pCascadeBuffer || !m_pPageTableRT || !
            m_pPhysicalPoolRT)
            return;

        const UINT dimPages = m_virtualShadowMap.DimPages;
        const UINT clipmapCount = m_virtualShadowMap.ClipmapCount;
        if (dimPages == 0 || clipmapCount == 0)
            return;

        UploadSceneData(*ctx.pRenderList);
        if (!m_pMeshDataBuffer || m_cachedCommandCount == 0)
            return;

        auto* command = ctx.pCommand;
        auto* material = m_pMaterial.get();
        const auto passID = DEPTH_WRITE_PASS;
        auto& passData = material->GetPassData(passID);
        if (!passData.pPipelineStateObject)
            return;

        const char* passName = passData.Name.c_str();
        PIXHelper pix(command->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        pipelineStateData.m_renderTargets = {};
        pipelineStateData.m_depthStencilTarget = nullptr;
        command->SetPipeline(pipelineStateData);
        ctx.bindSpaceResource(material, passData, PER_FRAME_SPACE);

        command->AddBarrier(m_pPageTableRT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, false);
        command->AddBarrier(m_pPhysicalPoolRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        command->SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const UINT virtualRes = m_virtualShadowMap.GetVirtualResolution();
        command->SetDefaultViewportAndScissor(UINT2(virtualRes, virtualRes));

        material->SetUINT(ShaderIDs::g_DimPages, dimPages, passID);
        material->SetUINT(ShaderIDs::g_CascadeBufferSRV, m_pCascadeBuffer->GetResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_PageTableSRV, m_pPageTableRT->GetSRVResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_PhysicalPoolUAV, m_pPhysicalPoolRT->GetUAVResourceHeapIndex(), passID);

        for (UINT clipmapIdx = 0; clipmapIdx < clipmapCount; ++clipmapIdx)
        {
            material->SetUINT(ShaderIDs::g_ClipmapIndex, clipmapIdx, passID);
            ctx.bindSpaceResource(material, passData, PER_PASS_SPACE);
            command->GetCommandList()->ExecuteIndirect(
                m_pCommandSignature.Get(),
                m_cachedCommandCount,
                m_pIndirectDataBuffer->GetResource().Get(),
                0,
                nullptr,
                0);
        }

        command->AddUAVBarrier(m_pPhysicalPoolRT);

        if (ctx.pGPUTimer)
            ctx.pGPUTimer->GetTimeStamp(command->GetCommandList(), (std::string("Shadow/VSM") + passName).c_str());
    }

    void VSMShadowTechnique::ProjectShadow(ShadowEvalContext& ctx)
    {
        const UINT dimPages = m_virtualShadowMap.DimPages;
        const UINT clipmapCount = m_virtualShadowMap.ClipmapCount;
        if (!m_pMaterial || !ctx.bindSpaceResource || !m_pCascadeBuffer || !m_pPageTableRT || !m_pPhysicalPoolRT ||
            ctx.shadowMaskWidth == 0 || ctx.shadowMaskHeight == 0 || dimPages == 0 || clipmapCount == 0)
        {
            if (ctx.clearShadowMaskToLit)
                ctx.clearShadowMaskToLit(ctx.pShadowMaskRT);
            return;
        }

        auto* command = ctx.pCommand;
        auto* material = m_pMaterial.get();
        const auto passID = PROJECT_SHADOW_PASS;
        auto& passData = material->GetPassData(passID);
        if (!passData.pPipelineStateObject)
        {
            if (ctx.clearShadowMaskToLit)
                ctx.clearShadowMaskToLit(ctx.pShadowMaskRT);
            return;
        }

        const char* passName = passData.Name.c_str();
        PIXHelper pix(command->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        command->SetPipeline(pipelineStateData);
        ctx.bindSpaceResource(material, passData, PER_FRAME_SPACE);

        if (auto* gBuffer3 = RenderTargetManager::GetInstance().GetRenderTexture(
            RenderResource::GetInstance().GetPropertyName(GBufferPass::RenderTextureIDs::GBuffer3ID)))
        {
            command->AddBarrier(gBuffer3,
                                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                false);
        }
        command->AddBarrier(m_pPageTableRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        command->AddBarrier(m_pPhysicalPoolRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        command->AddBarrier(ctx.pShadowMaskRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        const auto& vsmParam = UserData::GetInstance().vsmParameter;
        material->SetMatrix(ShaderIDs::g_CurrJitterViewProjInv, GBufferPass::TAAData::Curr_Jitter_ViewProj_I, passID);
        material->SetFloat4(ShaderIDs::g_ScreenSize, GetScreenSize(ctx.shadowMaskWidth, ctx.shadowMaskHeight), passID);
        material->SetUINT(ShaderIDs::g_ClipmapCount, clipmapCount, passID);
        material->SetUINT(ShaderIDs::g_DimPages, dimPages, passID);
        material->SetInt(ShaderIDs::g_FirstLevel, m_virtualShadowMap.FirstLevel, passID);
        material->SetFloat(ShaderIDs::g_ResolutionLodBias, vsmParam.resolutionLodBias, passID);
        material->SetFloat(ShaderIDs::g_NormalBiasTexels, vsmParam.normalBiasTexels, passID);
        material->SetUINT(ShaderIDs::g_CascadeBufferSRV, m_pCascadeBuffer->GetResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_PageTableSRV, m_pPageTableRT->GetSRVResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_PhysicalPoolSRV, m_pPhysicalPoolRT->GetSRVResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_ShadowMaskUAV, ctx.pShadowMaskRT->GetUAVResourceHeapIndex(), passID);
        ctx.bindSpaceResource(material, passData, PER_PASS_SPACE);

        const auto groupSize = passData.GetKernelThreadGroupSizes();
        command->Dispatch2D(ctx.shadowMaskWidth, ctx.shadowMaskHeight, groupSize.x, groupSize.y);
        command->AddUAVBarrier(ctx.pShadowMaskRT, false);
        command->AddBarrier(ctx.pShadowMaskRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        if (ctx.pGPUTimer)
            ctx.pGPUTimer->GetTimeStamp(command->GetCommandList(), (std::string("Shadow/VSM") + passName).c_str());
    }

    void VSMShadowTechnique::Visualize(ShadowEvalContext& ctx)
    {
        const auto& userData = UserData::GetInstance();
        UINT visualizeMode;
        switch (userData.debugMode)
        {
        case DebugMode::VSMClipmapLevel:
            visualizeMode = 0;
            break;
        case DebugMode::VSMVirtualPage:
            visualizeMode = 1;
            break;
        case DebugMode::VSMPageRequest:
            visualizeMode = 2;
            break;
        case DebugMode::VSMPageAllocation:
            visualizeMode = 3;
            break;
        case DebugMode::VSMPhysicalPool:
            visualizeMode = 4;
            break;
        default:
            return;
        }

        if (!m_pMaterial || !ctx.bindSpaceResource || !m_pPageRequestRT || !m_pCascadeBuffer ||
            !m_pPageTableRT || !m_pAllocCounterBuffer || !m_pPhysicalPoolRT ||
            ctx.shadowMaskWidth == 0 || ctx.shadowMaskHeight == 0)
            return;

        auto& rtManager = RenderTargetManager::GetInstance();
        auto* gBuffer3 = rtManager.GetRenderTexture(
            RenderResource::GetInstance().GetPropertyName(GBufferPass::RenderTextureIDs::GBuffer3ID));
        if (!gBuffer3)
            return;

        // Reuse existing m_pVisualizeRT when shrinking or changing VSM settings so resizing never churns Bindless slots.
        const UINT texWidth = m_pVisualizeRT && m_pVisualizeRT->GetTexture()
                                  ? static_cast<UINT>(m_pVisualizeRT->GetWidth())
                                  : 0u;
        const UINT texHeight = m_pVisualizeRT && m_pVisualizeRT->GetTexture()
                                   ? static_cast<UINT>(m_pVisualizeRT->GetHeight())
                                   : 0u;
        if (!m_pVisualizeRT || !m_pVisualizeRT->GetTexture() ||
            ctx.shadowMaskWidth > texWidth || ctx.shadowMaskHeight > texHeight)
        {
            if (m_pDevice && m_pVisualizeRT)
                m_pDevice->WaitForIdle();

            const UINT allocWidth = (std::max)(ctx.shadowMaskWidth, texWidth);
            const UINT allocHeight = (std::max)(ctx.shadowMaskHeight, texHeight);
            m_pVisualizeRT = rtManager.CreateRWRenderTexture(allocWidth,
                                                             allocHeight,
                                                             DXGI_FORMAT_R8G8B8A8_UNORM,
                                                             true,
                                                             kVisualizeRTName);
            if (!m_pVisualizeRT || !m_pVisualizeRT->GetTexture())
            {
                rtManager.DestroyRenderTexture(kVisualizeRTName);
                m_pVisualizeRT = nullptr;
                m_visualizeWidth = m_visualizeHeight = 0;
                return;
            }
        }
        m_visualizeWidth = ctx.shadowMaskWidth;
        m_visualizeHeight = ctx.shadowMaskHeight;

        auto* command = ctx.pCommand;
        auto* material = m_pMaterial.get();
        const auto passID = VISUALIZE_PASS;
        auto& passData = material->GetPassData(passID);
        PIXHelper pix(command->GetCommandList(), passData.Name.c_str());
        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        command->SetPipeline(pipelineStateData);
        ctx.bindSpaceResource(material, passData, PER_FRAME_SPACE);

        command->AddBarrier(gBuffer3,
                            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                            false);
        command->AddBarrier(m_pPageRequestRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        command->AddBarrier(m_pPageTableRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        command->AddBarrier(m_pAllocCounterBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        command->AddBarrier(m_pPhysicalPoolRT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        command->AddBarrier(m_pVisualizeRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        material->SetMatrix(ShaderIDs::g_CurrJitterViewProjInv, GBufferPass::TAAData::Curr_Jitter_ViewProj_I, passID);
        material->SetFloat4(ShaderIDs::g_ScreenSize, GetScreenSize(m_visualizeWidth, m_visualizeHeight), passID);
        material->SetUINT(ShaderIDs::g_ClipmapCount, GetClipmapCount(), passID);
        material->SetUINT(ShaderIDs::g_DimPages, GetDimPages(), passID);
        material->SetInt(ShaderIDs::g_FirstLevel, GetFirstLevel(), passID);
        material->SetFloat(ShaderIDs::g_ResolutionLodBias, userData.vsmParameter.resolutionLodBias, passID);
        material->SetFloat(ShaderIDs::g_NormalBiasTexels, userData.vsmParameter.normalBiasTexels, passID);
        material->SetUINT(ShaderIDs::g_CascadeBufferSRV, m_pCascadeBuffer->GetResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_VisualizeMode, visualizeMode, passID);
        material->SetUINT(ShaderIDs::g_PageRequestSRV, m_pPageRequestRT->GetSRVResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_OutputUAV, m_pVisualizeRT->GetUAVResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_MaxPhysPages, GetMaxPhysicalPages(), passID);
        material->SetUINT(ShaderIDs::g_PageTableSRV, m_pPageTableRT->GetSRVResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_AllocCounterSRV, m_pAllocCounterBuffer->GetResourceHeapIndex(), passID);
        material->SetUINT(ShaderIDs::g_PhysPoolPagesX, GetPhysicalPoolPagesPerAxis(), passID);
        material->SetUINT(ShaderIDs::g_PhysicalPoolSRV, m_pPhysicalPoolRT->GetSRVResourceHeapIndex(), passID);
        ctx.bindSpaceResource(material, passData, PER_PASS_SPACE);

        const auto groupSize = passData.GetKernelThreadGroupSizes();
        command->Dispatch2D(m_visualizeWidth, m_visualizeHeight, groupSize.x, groupSize.y);
        command->AddBarrier(m_pVisualizeRT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
}