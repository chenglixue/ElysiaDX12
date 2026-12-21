#include "stdafx.h"
#include "../public/GBufferPass.h"

#include "../public/PreDrawPass.h"
#include "../public/GIPass.h"
#include "Editor/public/UserData.h"
#include "Programs/public/PIXHelper.h"

#include "Runtime/Core/public/DX12GraphicsContext.h"
#include "Runtime/Core/public/DX12TextureBuffer.h"
#include "Runtime/Core/public/DX12Shader.h"
#include "Runtime/Core/public/DX12UploadContext.h"

#include "Runtime/Resource/Model/public/ModelManager.h"

#include "Runtime/RenderCore/public/RenderResource.h"
#include "Runtime/RenderCore/public/RenderTexture.h"
#include "Runtime/RenderCore/public/Material.h"
#include "Runtime/RenderCore/public/DX12Camera.h"
#include "Runtime/RenderCore/public/BufferManager.h"
#include "Runtime/RenderCore/public/RenderTargetManager.h"
#include "Runtime/RenderCore/public/CameraManager.h"
#include "Runtime/RenderCore/public/PSOManager.h"
#include "Runtime/RenderCore/public/MeshRenderer.h"
#include "Runtime/RenderCore/public/SceneManager.h"
#include "Runtime/RenderCore/public/ShaderVariantManager.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace ElysiaRenderer
{
    using namespace ElysiaModel;

    GBufferPass::GBufferPass()
        : BasePass()
    {
        m_indirectCommands.reserve(Max_RenderItem_Count);
        m_meshDatas.reserve(Max_RenderItem_Count);
        m_aabbDatas.reserve(Max_RenderItem_Count);
        EnsureGPUBuffers();
    }

    GBufferPass::~GBufferPass()
    {
        Dispose();
    }

    void GBufferPass::EnsureGPUBuffers()
    {
        if (!m_pMeshDataBuffer)
        {
            m_pMeshDataBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"GBuffer Mesh Data Buffer",
                .stride = sizeof(MeshData),
                .size = static_cast<UINT64>(Max_RenderItem_Count) * sizeof(MeshData),
                .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
                .accessFlags = BufferAccessFlags::GPUOnly,
                .isRawAccess = false,
            });
        }

        if (!m_pAllIndirectCommandsBuffer)
        {
            m_pAllIndirectCommandsBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"GBuffer All Indirect Commands Buffer",
                .stride = sizeof(IndirectCommand),
                .size = static_cast<UINT64>(Max_RenderItem_Count) * sizeof(IndirectCommand),
                .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
                .accessFlags = BufferAccessFlags::GPUOnly,
                .isRawAccess = false,
            });
        }

        if (!m_pCulledIndirectCommandsBuffer)
        {
            m_pCulledIndirectCommandsBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"GBuffer Culled Indirect Commands Buffer",
                .stride = sizeof(IndirectCommand),
                .size = static_cast<UINT64>(Max_RenderItem_Count) * sizeof(IndirectCommand),
                .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
                .accessFlags = BufferAccessFlags::GPUOnly,
                .isRawAccess = false,
                .isIndirectBuffer = true,
            });
        }

        if (!m_pAABBBuffer)
        {
            m_pAABBBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"GBuffer AABB Buffer",
                .stride = sizeof(AABBInstanceData),
                .size = static_cast<UINT64>(Max_RenderItem_Count) * sizeof(AABBInstanceData),
                .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
                .accessFlags = BufferAccessFlags::GPUOnly,
                .isRawAccess = false,
            });
        }

        if (!m_pCullCounterBuffer)
        {
            m_pCullCounterBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"GBuffer Cull Counter Buffer",
                .stride = sizeof(UINT),
                .size = 4ull * sizeof(UINT),
                .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
                .accessFlags = BufferAccessFlags::GPUOnly,
                .isRawAccess = false,
                .isIndirectBuffer = true,
            });
        }

        if (!m_pOccludedIndexBuffer)
        {
            m_pOccludedIndexBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"GBuffer Occluded Index Buffer",
                .stride = sizeof(UINT),
                .size = static_cast<UINT64>(Max_RenderItem_Count) * sizeof(UINT),
                .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
                .accessFlags = BufferAccessFlags::GPUOnly,
                .isRawAccess = false,
            });
        }

        if (!m_pPass2DispatchArgsBuffer)
        {
            m_pPass2DispatchArgsBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"GBuffer Pass2 Dispatch Args Buffer",
                .stride = sizeof(UINT),
                .size = 4ull * sizeof(UINT),
                .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
                .accessFlags = BufferAccessFlags::GPUOnly,
                .isRawAccess = false,
                .isIndirectBuffer = true,
            });
        }

        for (UINT i = 0; i < Counter_Readback_Slots; ++i)
        {
            if (!m_pCounterReadBackBuffers[i])
            {
                m_pCounterReadBackBuffers[i] = BufferManager::GetInstance().CreateReadBackBuffer(
                    4 * sizeof(UINT),
                    "GBuffer_CullCounter_Readback_" + std::to_string(i));
                m_hasReadbackData[i] = false;
            }
        }

        if (m_uploads.empty())
        {
            m_uploads.reserve(3);

            auto* pMeshUpload = new DX12BufferUpload();
            pMeshUpload->buffer = m_pMeshDataBuffer;
            pMeshUpload->bufferDataSize = 0;
            pMeshUpload->pBufferData = std::make_unique<uint8_t[]>(
                static_cast<size_t>(Max_RenderItem_Count) * sizeof(MeshData));
            m_uploads.emplace_back(pMeshUpload);

            auto* pCmdUpload = new DX12BufferUpload();
            pCmdUpload->buffer = m_pAllIndirectCommandsBuffer;
            pCmdUpload->bufferDataSize = 0;
            pCmdUpload->pBufferData = std::make_unique<uint8_t[]>(
                static_cast<size_t>(Max_RenderItem_Count) * sizeof(IndirectCommand));
            m_uploads.emplace_back(pCmdUpload);

            auto* pAabbUpload = new DX12BufferUpload();
            pAabbUpload->buffer = m_pAABBBuffer;
            pAabbUpload->bufferDataSize = 0;
            pAabbUpload->pBufferData = std::make_unique<uint8_t[]>(
                static_cast<size_t>(Max_RenderItem_Count) * sizeof(AABBInstanceData));
            m_uploads.emplace_back(pAabbUpload);
        }
    }

    void GBufferPass::DestroyGPUBuffers()
    {
        auto destroyBuffer = [](BufferHandle& handle)
        {
            if (handle)
            {
                BufferManager::GetInstance().DestoryBuffer(handle);
                handle.reset();
            }
        };

        destroyBuffer(m_pMeshDataBuffer);
        destroyBuffer(m_pAllIndirectCommandsBuffer);
        destroyBuffer(m_pCulledIndirectCommandsBuffer);
        destroyBuffer(m_pAABBBuffer);
        destroyBuffer(m_pCullCounterBuffer);
        destroyBuffer(m_pOccludedIndexBuffer);
        destroyBuffer(m_pPass2DispatchArgsBuffer);
        for (UINT i = 0; i < Counter_Readback_Slots; ++i)
        {
            destroyBuffer(m_pCounterReadBackBuffers[i]);
            m_hasReadbackData[i] = false;
        }

        for (auto* pUpload : m_uploads)
        {
            delete pUpload;
        }
        m_uploads.clear();
        m_cachedTopologyVersion = 0;
        m_cachedTransformVersion = 0;
        m_cachedMaterialVersion = 0;
        m_cachedItemCount = 0;
    }

    void GBufferPass::Configure()
    {
        EnsureGPUBuffers();

        m_displayWidth = static_cast<UINT>(m_displaySize.x);
        m_displayHeight = static_cast<UINT>(m_displaySize.y);
        m_cameraWidth = std::max(1u, static_cast<UINT>(std::floor(m_displaySize.x * UserData::GetInstance().taaParameter.sampleRate)));
        m_cameraHeight = std::max(1u, static_cast<UINT>(std::floor(m_displaySize.y * UserData::GetInstance().taaParameter.sampleRate)));
        CreateRTs();
        m_isFirstFrame = true;

        m_shaderPasses.assign(std::begin(PassData), std::end(PassData));
        if (!m_pMaterial)
        {
            m_pMaterial = std::make_unique<Material>(m_pDevice, m_shaderPasses);
        }
        UpdatePipeline();
    }

    void GBufferPass::Render(ElysiaEngine::FrameContext& context)
    {
        PIXHelper pix(m_pCommand->GetCommandList(), "GBuffer Pass");
        m_pCamera = context.pCamera;
        m_pGPUTimer = context.pGPUTimer;

        const auto& renderList = context.GetRenderList();
        const UINT itemCount = std::min(static_cast<UINT>(renderList.size()), Max_RenderItem_Count);
        if (!m_pCamera)
        {
            m_renderCount = 0;
            return;
        }

        UpdateTAAMatrices();

        if (itemCount == 0)
        {
            for (auto& RT : m_GBufferRTs)
            {
                m_pCommand->AddBarrier(RT, D3D12_RESOURCE_STATE_RENDER_TARGET, false);
            }
            m_pCommand->AddBarrier(m_pCameraDepthRT, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            for (auto& RT : m_GBufferRTs)
            {
                m_pCommand->ClearRenderTarget(RT, Color::Black);
            }
            m_pCommand->ClearDepthStencilTarget(m_pCameraDepthRT, 1.f, 0);
            for (auto& RT : m_GBufferRTs)
            {
                m_pCommand->AddBarrier(RT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, false);
            }
            m_pCommand->AddBarrier(m_pCameraDepthRT,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                   D3D12_RESOURCE_STATE_DEPTH_READ);
            m_renderCount = 0;
            m_isFirstFrame = true;
            return;
        }

        UploadSceneData(renderList, itemCount);

        const bool useHiZ = UserData::GetInstance().EnableHIZ && !m_isFirstFrame && m_pHIZTex != nullptr;

        // Pass 1: Current frustum + Previous-frame Hi-Z (using previous frame's jittered VP).
        ClearCounterBuffer();
        DoCullingPass1(itemCount, useHiZ);
        DrawGBufferPass(context, itemCount, /*clearTargets=*/true, /*counterOffsetBytes=*/0u);

        // Rebuild current-frame Hi-Z from Pass 1 depth.
        BuildHiZ("Pass 1");

        // Pass 2: Re-test ONLY objects occluded in Pass 1 against fresh current-frame Hi-Z,
        // and draw newly disoccluded objects without clearing GBuffer/Depth.
        if (useHiZ)
        {
            PreparePass2Args();
            DoCullingPass2(itemCount);
            DrawGBufferPass(context, itemCount, /*clearTargets=*/false, /*counterOffsetBytes=*/2u * sizeof(UINT));

            // Refresh Hi-Z with Pass 1 + Pass 2 complete depth for next frame's Pass 1 and DebugPass.
            BuildHiZ("Pass 2");
        }

        // Transition GBuffers & Depth for downstream passes.
        for (auto& RT : m_GBufferRTs)
        {
            m_pCommand->AddBarrier(RT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, false);
        }
        m_pCommand->AddBarrier(m_pCameraDepthRT,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                               D3D12_RESOURCE_STATE_DEPTH_READ);

        CopyAndReadGPUCounter();

        TAAData::Pre_View_M = m_pCamera->GetViewMat();
        TAAData::Pre_View_I_M = m_pCamera->GetViewMat().Invert();
        TAAData::Pre_Proj_M = m_currMatrixP;
        TAAData::Pre_Proj_I_M = m_currMatrixP.Invert();
        TAAData::Pre_ViewProj_M = m_currMatrixVP;
        TAAData::Pre_ViewProj_I_M = m_currMatrixVP_I;
        m_preJitterMatrixVP = m_currJitterMatrixVP;
        m_isFirstFrame = false;
    }

    void GBufferPass::Dispose()
    {
        DestroyGPUBuffers();
        m_pCommandSignature.Reset();
        m_pDispatchCommandSignature.Reset();
        m_pHIZTex = nullptr;
        m_GBufferRTs.clear();
        m_isFirstFrame = true;
    }

    void GBufferPass::CreateRTs()
    {
        m_GBufferRTs.clear();
        // Base Color, ShadingModel
        {
            auto pGBufferRT = RenderTargetManager::GetInstance().CreateRenderTexture(
                static_cast<UINT64>(m_cameraWidth),
                static_cast<UINT64>(m_cameraHeight),
                DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::GBuffer0ID));
            m_GBufferRTs.emplace_back(std::move(pGBufferRT));
        }

        // Metallic, Specular, Roughness, AO
        {
            auto pGBufferRT = RenderTargetManager::GetInstance().CreateRenderTexture(
                static_cast<UINT64>(m_cameraWidth),
                static_cast<UINT64>(m_cameraHeight),
                DXGI_FORMAT_R8G8B8A8_UNORM,
                RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::GBuffer1ID));
            m_GBufferRTs.emplace_back(std::move(pGBufferRT));
        }

        // Encode World Tangent, Anisotropy
        {
            auto pGBufferRT = RenderTargetManager::GetInstance().CreateRenderTexture(
                static_cast<UINT64>(m_cameraWidth),
                static_cast<UINT64>(m_cameraHeight),
                DXGI_FORMAT_R8G8B8A8_UNORM,
                RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::GBuffer2ID));
            m_GBufferRTs.emplace_back(std::move(pGBufferRT));
        }

        // Encode World Normal, per object data
        {
            auto pGBufferRT = RenderTargetManager::GetInstance().CreateRenderTexture(
                static_cast<UINT64>(m_cameraWidth),
                static_cast<UINT64>(m_cameraHeight),
                DXGI_FORMAT_R10G10B10A2_UNORM,
                RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::GBuffer3ID));
            m_GBufferRTs.emplace_back(std::move(pGBufferRT));
        }

        // Emission, opacity
        {
            auto pGBufferRT = RenderTargetManager::GetInstance().CreateRenderTexture(
                static_cast<UINT64>(m_cameraWidth),
                static_cast<UINT64>(m_cameraHeight),
                DXGI_FORMAT_R10G10B10A2_UNORM,
                RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::GBuffer4ID));
            m_GBufferRTs.emplace_back(std::move(pGBufferRT));
        }

        // Velocity
        {
            auto pGBufferRT = RenderTargetManager::GetInstance().CreateRenderTexture(
                static_cast<UINT64>(m_cameraWidth),
                static_cast<UINT64>(m_cameraHeight),
                DXGI_FORMAT_R16G16B16A16_SNORM,
                RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::GBuffer5ID));
            m_GBufferRTs.emplace_back(std::move(pGBufferRT));
        }

        // Subsurface / Hair extra data
        {
            auto pGBufferRT = RenderTargetManager::GetInstance().CreateRenderTexture(
                static_cast<UINT64>(m_cameraWidth),
                static_cast<UINT64>(m_cameraHeight),
                DXGI_FORMAT_R8G8B8A8_UNORM,
                RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::GBuffer6ID));
            m_GBufferRTs.emplace_back(std::move(pGBufferRT));
        }

        m_HIZWidth = std::max(1u, std::bit_ceil(m_cameraWidth) >> 1);
        m_HIZHeight = std::max(1u, std::bit_ceil(m_cameraHeight) >> 1);
        m_HIZMipmapCount = static_cast<int>(std::floor(std::log2(std::max(m_HIZWidth, m_HIZHeight)))) + 1;
        m_pHIZTex = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            m_HIZWidth,
            m_HIZHeight,
            DXGI_FORMAT_R32_FLOAT,
            true,
            m_HIZMipmapCount,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::GBufferHIZID));
    }

    std::vector<DX12TextureResource*> GBufferPass::GetGBuffers()
    {
        std::vector<DX12TextureResource*> temp{};
        temp.reserve(m_GBufferRTs.size());
        for (auto& RT : m_GBufferRTs)
        {
            temp.emplace_back(RT->GetTexture());
        }
        return temp;
    }

    void GBufferPass::UpdatePipeline()
    {
        if (!m_pMaterial)
            return;

        UpdateGBufferPassVariant(DRAW_GBUFFER_PASS);
        UpdateCSVariant(CS_GBuffer_COPY_DEPTH);
        UpdateCSVariant(CS_GBuffer_HIZ);
        UpdateCSVariant(CS_CLEAR_COUNTER_BUFFER);
        UpdateCSVariant(CS_GBUFFER_CULLING_PASS1);
        UpdateCSVariant(CS_PREPARE_PASS2_ARGS);
        UpdateCSVariant(CS_GBUFFER_CULLING_PASS2);
    }

    void GBufferPass::UpdateGBufferPassVariant(UINT passIndex)
    {
        std::vector<std::wstring> enableKeywords{};

        auto& passData = m_pMaterial->GetPassData(passIndex);
        auto VariantManager = passData.pShader->GetVariantManager();
        passData.pCurrVariantData = &VariantManager->GetOrCompileVariantByNames(enableKeywords);

        RenderTargetDesc RTDesc = RenderTargetDesc
        {
            .m_numRenderTargets = static_cast<UINT8>(m_GBufferRTs.size()),
            .m_depthStencilFormat = m_pCameraDepthRT->GetFormat(),
        };
        for (size_t i = 0; i < m_GBufferRTs.size(); ++i)
        {
            RTDesc.m_renderTargetFormats[i] = m_GBufferRTs[i]->GetFormat();
        }
        passData.pPipelineStateObject = PSOManager::GetInstance().GetGraphicsPipelineState(
            m_pDevice,
            m_pMaterial.get(),
            passIndex,
            RTDesc);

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

            m_pDevice->GetDevice()->CreateCommandSignature(&desc,
                                                           passData.pRootSignature->GetSignature().Get(),
                                                           IID_PPV_ARGS(&m_pCommandSignature));
        }

        if (!m_pDispatchCommandSignature)
        {
            D3D12_INDIRECT_ARGUMENT_DESC args[1] = {};
            args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;

            D3D12_COMMAND_SIGNATURE_DESC desc = {};
            desc.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
            desc.NumArgumentDescs = 1;
            desc.pArgumentDescs = args;

            m_pDevice->GetDevice()->CreateCommandSignature(&desc,
                                                           nullptr,
                                                           IID_PPV_ARGS(&m_pDispatchCommandSignature));
        }
    }

    void GBufferPass::UpdateCSVariant(UINT passIndex)
    {
        std::vector<std::wstring> enableKeywords{};

        auto passID = PassID(passIndex);
        auto& passData = m_pMaterial->GetPassData(passID);
        auto VariantManager = passData.pShader->GetVariantManager();
        passData.pCurrVariantData = &VariantManager->GetOrCompileVariantByNames(enableKeywords);

        passData.pPipelineStateObject =
            PSOManager::GetInstance().GetComputePipelineState(
                m_pDevice,
                m_pMaterial.get(),
                passID);
    }

    void GBufferPass::UpdateTAAMatrices()
    {
        auto viewMatrix = m_pCamera->GetViewMat();
        auto projMatrix = m_currMatrixP = m_pCamera->GetProjMat();

        m_jitterMatrixProj = projMatrix;

        m_preJitterUV = m_currJitterUV;
        m_currJitterUV = Jitter::SampleJitterUV(UserData::GetInstance().taaParameter.jitterType);
        m_jitterMatrixProj.m[2][0] += m_currJitterUV.x * 2.f / m_displayWidth * UserData::GetInstance().taaParameter.
            jitterIntensity;
        m_jitterMatrixProj.m[2][1] -= m_currJitterUV.y * 2.f / m_displayHeight * UserData::GetInstance().taaParameter.
            jitterIntensity;

        m_currMatrixVP = viewMatrix * projMatrix;
        m_currMatrixVP_I = m_currMatrixVP.Invert();
        m_currJitterMatrixVP = viewMatrix * m_jitterMatrixProj;
        TAAData::Curr_Jitter_ViewProj_I = m_currJitterMatrixVP.Invert();
    }

    void GBufferPass::UploadSceneData(const std::vector<RenderItem>& renderItems, UINT itemCount)
    {
        const auto& scene = SceneManager::GetInstance();
        const uint64_t topologyVersion = scene.GetTopologyVersion();
        const uint64_t transformVersion = scene.GetTransformVersion();
        const uint64_t materialVersion = scene.GetMaterialVersion();

        // Granular dirty checks backed by SceneManager epoch counters:
        // - Static frame: skip all 3 GPU uploads, CPU packing, memcpy, and barriers.
        // - Material edit only: upload MeshData only.
        // - Transform edit only: upload MeshData + AABB only (IndirectCommands unchanged).
        // - Topology / first frame: upload all 3 buffers.
        const bool needIndirectUpload = (m_cachedTopologyVersion != topologyVersion) ||
                                        (m_cachedItemCount != itemCount);
        const bool needAABBUpload = needIndirectUpload ||
                                    (m_cachedTransformVersion != transformVersion);
        const bool needMeshUpload = needAABBUpload ||
                                    (m_cachedMaterialVersion != materialVersion);

        if (!needMeshUpload)
            return;

        m_meshDatas.clear();
        if (needIndirectUpload)
            m_indirectCommands.clear();
        if (needAABBUpload)
            m_aabbDatas.clear();

        const UINT meshDataBufferIndex = m_pMeshDataBuffer->GetResourceHeapIndex();
        for (UINT i = 0; i < itemCount; ++i)
        {
            const auto& renderItem = renderItems[i];
            const auto& materialData = renderItem.GetMaterial();
            const auto& textureIndices = renderItem.textureIndices;
            const int shadingModel = materialData.shadingModelID >= 0
                                         ? materialData.shadingModelID
                                         : static_cast<int>(ShadingModel::DefaultLit);

            m_meshDatas.emplace_back(MeshData
            {
                .world_M = renderItem.worldMatrix,
                .opacity = materialData.opacity,
                .cutoff = materialData.alphaCutoff,
                .baseColorTexIndex = textureIndices.Albedo,
                .normalTexIndex = textureIndices.Normal,
                .metallicTexIndex = textureIndices.Metallic,
                .roughnessTexIndex = textureIndices.Roughness,
                .specularTexIndex = textureIndices.Specular,
                .metallicIntensity = materialData.metallicFactor,
                .baseColorTint = Vector4(materialData.albedoFactor.x,
                                         materialData.albedoFactor.y,
                                         materialData.albedoFactor.z,
                                         1.f),
                .emissionColorTint = Vector4(materialData.emissiveFactor.x,
                                             materialData.emissiveFactor.y,
                                             materialData.emissiveFactor.z,
                                             1.f),
                .roughnessIntensity = materialData.roughnessFactor,
                .normalIntensity = materialData.normalFactor,
                .emissionColorIndex = textureIndices.Emissive,
                .specular = materialData.specularFactor,
                .shadingModelID = shadingModel,
                .subsurfaceColor = materialData.subsurfaceColor,
                .backLit = materialData.backLit,
                .useSpecGlossTex = materialData.textureNames[static_cast<size_t>(MaterialTextureType::Specular)].empty()
                                       ? 0u
                                       : 1u,
                .padding = Vector2::Zero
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

            if (needAABBUpload)
            {
                AABBInstanceData aabbData{};
                if (renderItem.pAssociatedEntity)
                {
                    const auto worldAABB = renderItem.pAssociatedEntity->GetWorldAABB();
                    aabbData.Min = worldAABB.Center - worldAABB.Extents;
                    aabbData.Max = worldAABB.Center + worldAABB.Extents;
                }
                m_aabbDatas.emplace_back(aabbData);
            }
        }

        std::vector<DX12BufferUpload*> activeUploads;
        activeUploads.reserve(3);

        const size_t meshBytes = static_cast<size_t>(itemCount) * sizeof(MeshData);
        m_uploads[0]->buffer = m_pMeshDataBuffer;
        m_uploads[0]->bufferDataSize = meshBytes;
        memcpy(m_uploads[0]->pBufferData.get(), m_meshDatas.data(), meshBytes);
        m_pCommand->AddBarrier(*m_pMeshDataBuffer, D3D12_RESOURCE_STATE_COPY_DEST, false);
        activeUploads.push_back(m_uploads[0]);

        if (needIndirectUpload)
        {
            const size_t cmdBytes = static_cast<size_t>(itemCount) * sizeof(IndirectCommand);
            m_uploads[1]->buffer = m_pAllIndirectCommandsBuffer;
            m_uploads[1]->bufferDataSize = cmdBytes;
            memcpy(m_uploads[1]->pBufferData.get(), m_indirectCommands.data(), cmdBytes);
            m_pCommand->AddBarrier(*m_pAllIndirectCommandsBuffer, D3D12_RESOURCE_STATE_COPY_DEST, false);
            activeUploads.push_back(m_uploads[1]);
        }

        if (needAABBUpload)
        {
            const size_t aabbBytes = static_cast<size_t>(itemCount) * sizeof(AABBInstanceData);
            m_uploads[2]->buffer = m_pAABBBuffer;
            m_uploads[2]->bufferDataSize = aabbBytes;
            memcpy(m_uploads[2]->pBufferData.get(), m_aabbDatas.data(), aabbBytes);
            m_pCommand->AddBarrier(*m_pAABBBuffer, D3D12_RESOURCE_STATE_COPY_DEST, false);
            activeUploads.push_back(m_uploads[2]);
        }
        m_pCommand->FlushBarrier();

        BufferManager::GetInstance().UploadBufferData(m_pCommand, activeUploads);

        m_pCommand->AddBarrier(*m_pMeshDataBuffer,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                               false);
        if (needIndirectUpload)
            m_pCommand->AddBarrier(*m_pAllIndirectCommandsBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        if (needAABBUpload)
            m_pCommand->AddBarrier(*m_pAABBBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->FlushBarrier();

        m_cachedTopologyVersion = topologyVersion;
        m_cachedTransformVersion = transformVersion;
        m_cachedMaterialVersion = materialVersion;
        m_cachedItemCount = itemCount;
    }

    void GBufferPass::BuildHiZ(const char* passTag)
    {
        if (!m_pHIZTex || !m_pCameraDepthRT)
            return;

        m_pCommand->AddBarrier(m_pCameraDepthRT,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                               D3D12_RESOURCE_STATE_DEPTH_READ);
        CopyDepth(passTag);
        DoHIZ(passTag);
    }

    void GBufferPass::CopyDepth(const char* passTag)
    {
        auto passID = CS_GBuffer_COPY_DEPTH;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(m_pHIZTex, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_GBufferHIZTargetTexIndex,
                                 m_pHIZTex->GetUAVResourceHeapIndex(0),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_TargetSize,
                                   GetScreenSize(m_HIZWidth, m_HIZHeight),
                                   passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_SourceSize,
                                   GetScreenSize(m_cameraWidth, m_cameraHeight),
                                   passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(m_HIZWidth, threadGroupSize.x),
                                 CeilDivide(m_HIZHeight, threadGroupSize.y),
                                 1);
            m_pCommand->AddUAVBarrier(m_pHIZTex);
        }
        const std::string label = std::string("GBuffer/") + passName + " (" + passTag + ")";
        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), label.c_str());
    }

    void GBufferPass::DoHIZ(const char* passTag)
    {
        auto passID = CS_GBuffer_HIZ;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        UINT currWidth = m_HIZWidth;
        UINT currHeight = m_HIZHeight;

        m_pCommand->AddBarrier(m_pHIZTex, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        for (int i = 1; i < m_HIZMipmapCount; ++i)
        {
            const UINT lastWidth = currWidth;
            const UINT lastHeight = currHeight;
            currWidth = std::max(1u, (currWidth + 1u) >> 1);
            currHeight = std::max(1u, (currHeight + 1u) >> 1);

            m_pMaterial->SetUINT(ShaderIDs::g_GBufferHIZSourceTexIndex,
                                 m_pHIZTex->GetUAVResourceHeapIndex(static_cast<UINT>(i - 1)),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_GBufferHIZTargetTexIndex,
                                 m_pHIZTex->GetUAVResourceHeapIndex(static_cast<UINT>(i)),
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
            m_pCommand->AddUAVBarrier(m_pHIZTex);
        }
        m_pCommand->AddBarrier(m_pHIZTex,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const std::string label = std::string("GBuffer/") + passName + " (" + passTag + ")";
        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), label.c_str());
    }

    void GBufferPass::ClearCounterBuffer()
    {
        auto passID = CS_CLEAR_COUNTER_BUFFER;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(*m_pCullCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_CullCounterBufferUAVIndex,
                                 m_pCullCounterBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            SetSpaceResource(passData, PER_PASS_SPACE);
            m_pCommand->Dispatch(1, 1, 1);
            m_pCommand->AddUAVBarrier(m_pCullCounterBuffer);
        }
        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GBuffer/") + passName).c_str());
    }

    std::vector<Vector4> GBufferPass::ExtractFrustumPlanes(const Matrix& viewProj)
    {
        // Gribb-Hartmann inward-facing planes for row-vector mul(float4(P, 1), viewProj).
        std::vector<Vector4> frustumPlanes(6);

        // Left:   x >= -w
        frustumPlanes[0] = Vector4(viewProj._14 + viewProj._11,
                                   viewProj._24 + viewProj._21,
                                   viewProj._34 + viewProj._31,
                                   viewProj._44 + viewProj._41);
        // Right:  x <= w
        frustumPlanes[1] = Vector4(viewProj._14 - viewProj._11,
                                   viewProj._24 - viewProj._21,
                                   viewProj._34 - viewProj._31,
                                   viewProj._44 - viewProj._41);
        // Bottom: y >= -w
        frustumPlanes[2] = Vector4(viewProj._14 + viewProj._12,
                                   viewProj._24 + viewProj._22,
                                   viewProj._34 + viewProj._32,
                                   viewProj._44 + viewProj._42);
        // Top:    y <= w
        frustumPlanes[3] = Vector4(viewProj._14 - viewProj._12,
                                   viewProj._24 - viewProj._22,
                                   viewProj._34 - viewProj._32,
                                   viewProj._44 - viewProj._42);
        // Near:   z >= 0 (DirectX NDC Z in [0, 1])
        frustumPlanes[4] = Vector4(viewProj._13,
                                   viewProj._23,
                                   viewProj._33,
                                   viewProj._43);
        // Far:    z <= w
        frustumPlanes[5] = Vector4(viewProj._14 - viewProj._13,
                                   viewProj._24 - viewProj._23,
                                   viewProj._34 - viewProj._33,
                                   viewProj._44 - viewProj._43);

        for (int i = 0; i < 6; ++i)
        {
            const float length = std::sqrt(
                frustumPlanes[i].x * frustumPlanes[i].x +
                frustumPlanes[i].y * frustumPlanes[i].y +
                frustumPlanes[i].z * frustumPlanes[i].z);
            if (length > 1e-6f)
            {
                frustumPlanes[i] /= length;
            }
        }
        return frustumPlanes;
    }

    void GBufferPass::DoCullingPass1(UINT itemCount, bool useHiZ)
    {
        auto passID = CS_GBUFFER_CULLING_PASS1;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        const auto frustumPlanes = ExtractFrustumPlanes(m_currJitterMatrixVP);

        if (m_pHIZTex)
            m_pCommand->AddBarrier(m_pHIZTex,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                   D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                   false);
        m_pCommand->AddBarrier(*m_pCullCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(*m_pCulledIndirectCommandsBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(*m_pOccludedIndexBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix, m_currJitterMatrixVP, passID);
            m_pMaterial->SetMatrix(ShaderIDs::preViewProjMatrix, m_preJitterMatrixVP, passID);
            m_pMaterial->SetVector4Array(ShaderIDs::g_FrustumPlanes, frustumPlanes, passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_HIZTexSize,
                                   GetScreenSize(m_pHIZTex->GetWidth(), m_pHIZTex->GetHeight()),
                                   passID);
            m_pMaterial->SetUINT(ShaderIDs::g_TotalObjectCount, itemCount, passID);
            m_pMaterial->SetUINT(ShaderIDs::g_AABBInstanceDatasIndex,
                                 m_pAABBBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_AllIndirectCommandsIndex,
                                 m_pAllIndirectCommandsBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CulledIndirectCommandsUAVIndex,
                                 m_pCulledIndirectCommandsBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CullCounterBufferUAVIndex,
                                 m_pCullCounterBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_OccludedIndexBufferIndex,
                                 m_pOccludedIndexBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_HIZTexIndex,
                                 m_pHIZTex->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_HIZMipmapCount,
                                 static_cast<UINT>(m_HIZMipmapCount),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_EnableHIZ, useHiZ ? 1u : 0u, passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->Dispatch(CeilDivide(itemCount, Cull_Group_Size), 1, 1);
            m_pCommand->AddUAVBarrier(m_pCullCounterBuffer, false);
            m_pCommand->AddUAVBarrier(m_pCulledIndirectCommandsBuffer, false);
            m_pCommand->AddUAVBarrier(m_pOccludedIndexBuffer);
        }
        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GBuffer/") + passName).c_str());
    }

    void GBufferPass::PreparePass2Args()
    {
        auto passID = CS_PREPARE_PASS2_ARGS;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(*m_pCullCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(*m_pPass2DispatchArgsBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_CullCounterBufferUAVIndex,
                                 m_pCullCounterBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_Pass2DispatchArgsUAVIndex,
                                 m_pPass2DispatchArgsBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->Dispatch(1, 1, 1);
            m_pCommand->AddUAVBarrier(m_pPass2DispatchArgsBuffer, false);
        }
        m_pCommand->AddBarrier(*m_pPass2DispatchArgsBuffer, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GBuffer/") + passName).c_str());
    }

    void GBufferPass::DoCullingPass2(UINT itemCount)
    {
        if (!m_pDispatchCommandSignature)
            return;

        auto passID = CS_GBUFFER_CULLING_PASS2;
        auto& passData = m_pMaterial->GetPassData(passID);
        auto passName = passData.Name.c_str();
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(m_pHIZTex,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                               false);
        m_pCommand->AddBarrier(*m_pOccludedIndexBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        m_pCommand->AddBarrier(*m_pCullCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(*m_pCulledIndirectCommandsBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix, m_currJitterMatrixVP, passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_HIZTexSize,
                                   GetScreenSize(m_pHIZTex->GetWidth(), m_pHIZTex->GetHeight()),
                                   passID);
            m_pMaterial->SetUINT(ShaderIDs::g_TotalObjectCount, itemCount, passID);
            m_pMaterial->SetUINT(ShaderIDs::g_AABBInstanceDatasIndex,
                                 m_pAABBBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_AllIndirectCommandsIndex,
                                 m_pAllIndirectCommandsBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CulledIndirectCommandsUAVIndex,
                                 m_pCulledIndirectCommandsBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CullCounterBufferUAVIndex,
                                 m_pCullCounterBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_OccludedIndexBufferIndex,
                                 m_pOccludedIndexBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_HIZTexIndex,
                                 m_pHIZTex->GetSRVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_HIZMipmapCount,
                                 static_cast<UINT>(m_HIZMipmapCount),
                                 passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->GetCommandList()->ExecuteIndirect(m_pDispatchCommandSignature.Get(),
                                                          1,
                                                          m_pPass2DispatchArgsBuffer->GetResource().Get(),
                                                          0,
                                                          nullptr,
                                                          0);
            m_pCommand->AddUAVBarrier(m_pCullCounterBuffer, false);
            m_pCommand->AddUAVBarrier(m_pCulledIndirectCommandsBuffer);
        }
        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GBuffer/") + passName).c_str());
    }

    void GBufferPass::DrawGBufferPass(ElysiaEngine::FrameContext& context,
                                      UINT maxCommandCount,
                                      bool clearTargets,
                                      UINT counterOffsetBytes)
    {
        auto passID = DRAW_GBUFFER_PASS;
        auto& passData = m_pMaterial->GetPassData(passID);
        const std::string passLabel = clearTargets ? "GBuffer Draw Pass 1" : "GBuffer Draw Pass 2";
        PIXHelper pix(m_pCommand->GetCommandList(), passLabel.c_str());

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        pipelineStateData.m_renderTargets = std::move(GetGBuffers());
        pipelineStateData.m_depthStencilTarget = m_pCameraDepthRT->GetTexture();
        m_pCommand->SetPipeline(pipelineStateData);

        for (auto& RT : m_GBufferRTs)
        {
            m_pCommand->AddBarrier(RT, D3D12_RESOURCE_STATE_RENDER_TARGET, false);
        }
        m_pCommand->AddBarrier(m_pCameraDepthRT, D3D12_RESOURCE_STATE_DEPTH_WRITE, false);
        m_pCommand->AddBarrier(*m_pCulledIndirectCommandsBuffer, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, false);
        m_pCommand->AddBarrier(*m_pCullCounterBuffer, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);

        if (clearTargets)
        {
            for (auto& RT : m_GBufferRTs)
            {
                m_pCommand->ClearRenderTarget(RT, Color::Black);
            }
            m_pCommand->ClearDepthStencilTarget(m_pCameraDepthRT, 1.f, 0);
        }

        m_pCommand->SetDefaultViewportAndScissor(ElysiaHelper::UINT2(m_cameraWidth, m_cameraHeight));
        m_pCommand->SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        m_pMaterial->SetFloat4(ShaderIDs::screenSize,
                               GetScreenSize(Vector2(static_cast<float>(m_cameraWidth),
                                                     static_cast<float>(m_cameraHeight))),
                               passID);
        m_pMaterial->SetMatrix(ShaderIDs::viewMatrix, m_pCamera->GetViewMat(), passID);
        m_pMaterial->SetMatrix(ShaderIDs::viewMatrix_I, m_pCamera->GetViewMat().Invert(), passID);
        m_pMaterial->SetMatrix(ShaderIDs::projMatrix, m_currMatrixP, passID);
        m_pMaterial->SetMatrix(ShaderIDs::projMatrix_I, m_currMatrixP.Invert(), passID);
        m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix, m_currMatrixVP, passID);
        m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix_I, m_currMatrixVP_I, passID);
        m_pMaterial->SetMatrix(ShaderIDs::jitterProjMatrix, m_jitterMatrixProj, passID);
        m_pMaterial->SetMatrix(ShaderIDs::jitterProjMatrix_I, m_jitterMatrixProj.Invert(), passID);
        m_pMaterial->SetMatrix(ShaderIDs::pre_viewMatrix, TAAData::Pre_View_M, passID);
        m_pMaterial->SetMatrix(ShaderIDs::pre_viewMatrix_I, TAAData::Pre_View_I_M, passID);
        m_pMaterial->SetMatrix(ShaderIDs::pre_projMatrix, TAAData::Pre_Proj_M, passID);
        m_pMaterial->SetMatrix(ShaderIDs::pre_projMatrix_I, TAAData::Pre_Proj_I_M, passID);
        m_pMaterial->SetMatrix(ShaderIDs::pre_viewProjMatrix, TAAData::Pre_ViewProj_M, passID);
        m_pMaterial->SetMatrix(ShaderIDs::pre_viewProjMatrix_I, TAAData::Pre_ViewProj_I_M, passID);
        m_pMaterial->SetFloat3(GIPass::ShaderIDs::g_GridDimensions,
                               Vector3(static_cast<float>(GIPass::Grid_Dimensions.x),
                                       static_cast<float>(GIPass::Grid_Dimensions.y),
                                       static_cast<float>(GIPass::Grid_Dimensions.z)),
                               passID);
        m_pMaterial->SetFloat3(GIPass::ShaderIDs::g_GridOrigin, GIPass::m_gridOrigin, passID);
        m_pMaterial->SetFloat3(GIPass::ShaderIDs::g_GridSpacing, GIPass::m_gridSpacing, passID);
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
        m_pMaterial->SetFloat(ShaderIDs::g_CurveScale,
                              UserData::GetInstance().subsurfaceScatterParameter.CurveScale,
                              passID);
        m_pMaterial->SetFloat(ShaderIDs::g_MinCurve,
                              UserData::GetInstance().subsurfaceScatterParameter.MinCurve,
                              passID);

        SetSpaceResource(passData, PER_PASS_SPACE);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->GetCommandList()->ExecuteIndirect(m_pCommandSignature.Get(),
                                                      maxCommandCount,
                                                      m_pCulledIndirectCommandsBuffer->GetResource().Get(),
                                                      0,
                                                      m_pCullCounterBuffer->GetResource().Get(),
                                                      counterOffsetBytes);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GBuffer/") + passLabel).c_str());
    }

    void GBufferPass::CopyAndReadGPUCounter()
    {
        const UINT slot = m_pDevice->GetFrameID() % Counter_Readback_Slots;
        auto& readbackBuffer = m_pCounterReadBackBuffers[slot];
        if (!readbackBuffer)
            return;

        // Read the completed result from the previous cycle of this frame-in-flight slot
        // BEFORE issuing the new CopyBufferRegion (zero CPU-GPU race).
        if (m_hasReadbackData[slot])
        {
            uint32_t* pMappedData = nullptr;
            D3D12_RANGE readRange{0, 4 * sizeof(uint32_t)};
            if (SUCCEEDED(readbackBuffer->GetResource()->Map(0, &readRange, reinterpret_cast<void**>(&pMappedData))))
            {
                // Total rendered = Pass 1 visible + Pass 2 newly-disoccluded visible.
                m_renderCount = static_cast<int>(pMappedData[0] + pMappedData[2]);
                D3D12_RANGE writeRange{0, 0};
                readbackBuffer->GetResource()->Unmap(0, &writeRange);
            }
        }

        m_pCommand->AddBarrier(*m_pCullCounterBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE);
        m_pCommand->GetCommandList()->CopyBufferRegion(
            readbackBuffer->GetResource().Get(),
            0,
            m_pCullCounterBuffer->GetResource().Get(),
            0,
            4 * sizeof(UINT));
        m_pCommand->AddBarrier(*m_pCullCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        m_hasReadbackData[slot] = true;
    }
}
