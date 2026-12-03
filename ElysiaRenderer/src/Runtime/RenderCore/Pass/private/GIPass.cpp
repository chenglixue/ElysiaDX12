#include "stdafx.h"
#include "../public/GIPass.h"

#include "Editor/public/UserData.h"
#include "Programs/public/PIXHelper.h"
#include "Programs/public/SobolSequenceGenerator.h"
#include "Runtime/Core/public/DX12GraphicsContext.h"
#include "Runtime/Core/public/DX12Shader.h"
#include "Runtime/Core/public/DX12Device.h"
#include "Runtime/Core/public/ShaderBytecodeCache.h"
#include "Runtime/Core/public/DX12TextureBuffer.h"
#include "Runtime/Core/public/SwapChain.h"
#include "Runtime/Engine/ECS/public/Entity.h"
#include "Runtime/RenderCore/public/DX12Camera.h"

#include "Runtime/RenderCore/public/RenderResource.h"
#include "Runtime/RenderCore/public/RenderTexture.h"
#include "Runtime/RenderCore/public/Material.h"
#include "Runtime/RenderCore/public/MeshRenderer.h"
#include "Programs/public/Log.h"
#include "Runtime/RenderCore/public/PSOManager.h"
#include "Runtime/RenderCore/public/RenderPassResourceManager.h"
#include "Runtime/RenderCore/public/RenderTargetManager.h"
#include "Runtime/RenderCore/public/SceneManager.h"
#include "Runtime/RenderCore/public/ShaderVariantManager.h"


namespace ElysiaRenderer
{
    GIPass::GIPass()
        : BasePass()
    {

        BufferCreationDesc vertexBufferDesc =
        {
            .name = L"GI Vertex Buffer",
            .stride = sizeof(Vector3),
            .size = sizeof(Vector3) * NumVertices,
            .viewFlags = GPUResourceFlags::None,
            .accessFlags = BufferAccessFlags::GPUOnly,
            .isRawAccess = false,
            .InitData = m_probeVertices
        };
        BufferCreationDesc indexBufferDesc =
        {
            .name = L"GI Index Buffer",
            .stride = 0,
            .size = sizeof(INDEX_FORMAT) * NumIndices,
            .viewFlags = GPUResourceFlags::None,
            .accessFlags = BufferAccessFlags::GPUOnly,
            .isRawAccess = false,
            .InitData = m_probeIndices
        };
        m_vertexBuffer = BufferManager::GetInstance().CreateVertexBuffer(vertexBufferDesc);
        m_indexBuffer = BufferManager::GetInstance().CreateIndexBuffer(indexBufferDesc);

        m_vertexView = D3D12_VERTEX_BUFFER_VIEW
        {
            .BufferLocation = m_vertexBuffer->GetGPUAddress(),
            .SizeInBytes = static_cast<UINT>(NumVertices) * m_vertexBuffer->GetStride(),
            .StrideInBytes = m_vertexBuffer->GetStride()
        };
        m_indexView =
        {
            .BufferLocation = m_indexBuffer->GetGPUAddress(),
            .SizeInBytes = NumIndices * ElysiaModel::IndexSize(),
            .Format = ElysiaModel::IndexBufferFormat(),
        };

        m_pRayDataBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"DDGI Ray Data Buffer",
            .stride = sizeof(RayData),
            .size = sizeof(RayData) * Probe_Count * Rays_Per_Probe,
            .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
            .accessFlags = BufferAccessFlags::GPUOnly,
            .isRawAccess = false
        });

        m_pGIDataBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"DDGI GI Data Buffer",
            .stride = sizeof(GIData),
            .size = sizeof(GIData) * Probe_Count * Rays_Per_Probe,
            .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
            .accessFlags = BufferAccessFlags::GPUOnly,
            .isRawAccess = false
        });

        m_pProbeOffsetBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"Probe Offset Buffer",
            .stride = sizeof(Vector3),
            .size = sizeof(Vector3) * Probe_Count,
            .viewFlags = GPUResourceFlags::SRV | GPUResourceFlags::UAV,
            .accessFlags = BufferAccessFlags::GPUOnly,
        });

        m_pProbeStateBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"Probe State Buffer",
            .stride = sizeof(UINT),
            .size = sizeof(UINT) * Probe_Count,
            .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::GPUOnly,
        });

        m_pStaticAABBDataBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"Static AABB Buffer",
            .stride = sizeof(AABBData),
            .size = sizeof(AABBData) * Max_RenderItem_Count,
            .viewFlags = GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::HostWritable,
        });

        m_pProbeRelocationLUTBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"Probe Relocation LUT Buffer",
            .stride = sizeof(Vector4),
            .size = sizeof(Vector4) * 256,
            .viewFlags = GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::HostWritable,
        });

        m_pCascadeDataBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"DDGI Cascade Data Buffer",
            .stride = sizeof(DDGICascadeData),
            .size = sizeof(DDGICascadeData) * Cascade_Count,
            .viewFlags = GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::HostWritable,
        });

        // m_pCompactedRayDataBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        // {
        //     .name = L"Compacted RayData Buffer",
        //     .stride = sizeof(CompactedRay),
        //     .size = sizeof(CompactedRay) * Probe_Count * Rays_Per_Probe,
        //     .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
        //     .accessFlags = BufferAccessFlags::GPUOnly,
        // });
        //
        // m_pCompactedRayIndexBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        // {
        //     .name = L"Compacted Ray Index Buffer",
        //     .stride = sizeof(UINT),
        //     .size = sizeof(UINT) * Probe_Count * Rays_Per_Probe,
        //     .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
        //     .accessFlags = BufferAccessFlags::GPUOnly,
        // });
        //
        // m_pCounterBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        // {
        //     .name = L"Counter Buffer",
        //     .stride = sizeof(UINT),
        //     .size = 16,
        //     .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
        //     .accessFlags = BufferAccessFlags::GPUOnly,
        // });
        //
        // m_pIndirectArgsBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        // {
        //     .name = L"Indirect Args Buffer",
        //     .stride = sizeof(UINT3),
        //     .size = 256,
        //     .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
        //     .accessFlags = BufferAccessFlags::GPUOnly,
        // });

        m_pReservoirBuffer0 = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"Reservoir Buffer 0",
            .stride = sizeof(Reservoir),
            .size = sizeof(Reservoir) * Probe_Count * Rays_Per_Probe,
            .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::GPUOnly,
        });

        m_pReservoirBuffer1 = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
        {
            .name = L"Reservoir Buffer 1",
            .stride = sizeof(Reservoir),
            .size = sizeof(Reservoir) * Probe_Count * Rays_Per_Probe,
            .viewFlags = GPUResourceFlags::UAV | GPUResourceFlags::SRV,
            .accessFlags = BufferAccessFlags::GPUOnly,
        });

        m_DXRBlob = CompileRaytracingLibrary(L"Shaders\\public\\GI\\DDGI_Library.hlsl");
    }

    GIPass::~GIPass()
    {
        Dispose();
    }
    void GIPass::Dispose()
    {
        m_cachedTopologyVersion = 0;
        m_cachedTransformVersion = 0;
        m_cachedMaterialVersion = 0;
        m_sbtHitGroupCapacity = 0;
        m_raytracingSbtReady = false;
        m_volumeInitialized = false;
        m_probeScrollOffsets = {0, 0, 0};
        m_probeScrollDelta = {0, 0, 0};
        for (UINT c = 0; c < Cascade_Count; ++c)
        {
            m_cascadeScrollOffsets[c] = {0, 0, 0};
            m_cascadeScrollDeltas[c] = {0, 0, 0};
        }
        m_stbHelper.Clear();
        m_cachedMeshEntities.clear();
        m_tlasInstanceDescs.clear();
    }

    void GIPass::Configure()
    {
        if (!m_pDevice5)
            ThrowIfFailed(m_pDevice->GetDevice()->QueryInterface(IID_PPV_ARGS(&m_pDevice5)));

        m_halfWidth = UINT(m_displaySize.x) >> 1;
        m_halfHeight = UINT(m_displaySize.y) >> 1;
        m_quarterWidth = UINT(m_displaySize.x) >> 2;
        m_quarterHeight = UINT(m_displaySize.y) >> 2;

        m_pIrradianceRT = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            Grid_Dimensions.x * 8,
            Grid_Dimensions.y * Grid_Dimensions.z * Cascade_Count * 8,
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::IrradianceRTID));
        m_pDistanceRT = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            Grid_Dimensions.x * 16,
            Grid_Dimensions.y * Grid_Dimensions.z * Cascade_Count * 16,
            DXGI_FORMAT_R16G16_FLOAT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::DistanceRTID));

        m_pProbeOffsetIndexRT = RenderTargetManager::GetInstance().CreateRWRenderTexture(
            64,
            ceil(Probe_Count / 64),
            DXGI_FORMAT_R8_UINT,
            true,
            RenderResource::GetInstance().GetPropertyName(RenderTextureIDs::ProbeOffsetIndexRTID));

        // auto data = std::vector<UINT>(Probe_Count * Rays_Per_Probe, 0);
        // DX12BufferUpload uploadData = DX12BufferUpload
        // {
        //     .buffer = m_pCompactedRayIndexBuffer,
        //     .pBufferData = std::make_unique<uint8_t[]>(sizeof(UINT) * Probe_Count * Rays_Per_Probe),
        //     .bufferDataSize = sizeof(UINT) * Probe_Count * Rays_Per_Probe,
        // };
        // memcpy(uploadData.pBufferData.get(), data.data(), data.size() * sizeof(UINT));
        // BufferManager::GetInstance().UploadBufferData(m_pDevice->GetUploadContext(), &uploadData);

        auto pBufferData = DX12BufferUpload
        {
            .buffer = m_pProbeStateBuffer,
            .pBufferData = std::make_unique<uint8_t[]>(sizeof(UINT) * Probe_Count),
            .bufferDataSize = sizeof(UINT) * Probe_Count
        };
        memcpy(pBufferData.pBufferData.get(), m_probeStates.data(), sizeof(UINT) * Probe_Count);
        BufferManager::GetInstance().UploadBufferData(m_pDevice->GetUploadContext(), &pBufferData);

        memcpy(m_pProbeRelocationLUTBuffer->GetMappedBuffer(),
               GenerateRelocationLUT(m_gridSpacing).data(),
               sizeof(Vector4) * 256);

        m_shaderPasses.assign(std::begin(PassData), std::end(PassData));
        if (!m_pMaterial)
        {
            m_pMaterial = std::make_unique<Material>(m_pDevice, m_shaderPasses);
            UpdatePipeline();
        }
    }

    void GIPass::RebuildCachedMeshList()
    {
        const auto& roots = SceneManager::GetInstance().GetEntities();

        m_cachedMeshEntities.clear();
        m_AABBDatas.clear();

        // Every root is one loaded model; each mesh child owns one BLAS.
        // InstanceID in the TLAS stays 1:1 aligned with m_cachedMeshEntities.
        for (const auto& root : roots)
        {
            if (!root)
                continue;
            for (const auto& child : root->GetChildren())
            {
                if (!child || !child->pMeshRenderer || !child->pMeshRenderer->m_pModel)
                    continue;
                const auto& model = *child->pMeshRenderer->m_pModel;
                const auto& mesh = child->pMeshRenderer->GetMesh();
                if (!model.vertexBuffer || !model.indexBuffer)
                    continue;
                if (mesh.numVertices == 0 || mesh.numIndices == 0)
                    continue;
                m_cachedMeshEntities.push_back(child.get());
            }
        }

        if (m_cachedMeshEntities.empty())
            return;

        bool needFlushBarrier = false;
        for (Entity* currEntity : m_cachedMeshEntities)
        {
            if (!currEntity->GetBLASBuffer())
            {
                needFlushBarrier = true;
                currEntity->GenerateBLAS(m_pDevice5.Get(), m_pCommand);
            }
        }
        if (needFlushBarrier)
        {
            m_pCommand->FlushBarrier();
        }
    }

    void GIPass::UploadInstanceData()
    {
        if (m_cachedMeshEntities.empty())
            return;

        m_instanceDatas.clear();
        m_instanceDatas.reserve(m_cachedMeshEntities.size());
        for (Entity* currEntity : m_cachedMeshEntities)
        {
            const auto& mesh = currEntity->pMeshRenderer->GetMesh();
            const auto& model = *currEntity->pMeshRenderer->m_pModel;
            const auto& material = model.materials[mesh.materialIndex];
            m_instanceDatas.emplace_back(InstanceData
            {
                .BaseColorTexIndex = material.textures[UINT64(MaterialTextureType::Albedo)].GetResourceHeapIndex(),
                .NormalTexIndex = material.textures[UINT64(MaterialTextureType::Normal)].GetResourceHeapIndex(),
                .MetallicTexIndex = material.textures[UINT64(MaterialTextureType::Metallic)].GetResourceHeapIndex(),
                .RoughnessTexIndex = material.textures[UINT64(MaterialTextureType::Roughness)].GetResourceHeapIndex(),

                .VertexOffset = mesh.vtxOffset,
                .IndexOffset = mesh.idxOffset,
                .VertexBufferIndex = model.vertexBuffer->GetResourceHeapIndex(),
                .IndexBufferIndex = model.indexBuffer->GetResourceHeapIndex(),
                .BaseColor = Vector4(material.albedoFactor.x,
                                     material.albedoFactor.y,
                                     material.albedoFactor.z,
                                     material.opacity),
            });
        }

        const UINT64 instanceBytes = m_instanceDatas.size() * sizeof(InstanceData);
        if (!m_pInstanceDataBuffer || m_pInstanceDataBuffer->GetResourceDesc().Width < instanceBytes)
        {
            if (m_pInstanceDataBuffer)
                BufferManager::GetInstance().DestoryBuffer(m_pInstanceDataBuffer);
            m_pInstanceDataBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"GI Instance Data",
                .stride = sizeof(InstanceData),
                .size = instanceBytes,
                .viewFlags = GPUResourceFlags::SRV,
                .accessFlags = BufferAccessFlags::HostWritable,
                .isRawAccess = false,
                .InitData = m_instanceDatas.data(),
            });
        }
        else
        {
            memcpy(m_pInstanceDataBuffer->GetMappedBuffer(),
                   m_instanceDatas.data(),
                   instanceBytes);
        }
    }

    void GIPass::Render(FrameContext& context)
    {
        PIXHelper pix(m_pCommand->GetCommandList(), "GI Pass");
        m_pCamera = context.pCamera;
        m_pGPUTimer = context.pGPUTimer;
        m_frameIndex = context.frameIndex;

        auto& scene = SceneManager::GetInstance();
        const uint64_t topologyVersion = scene.GetTopologyVersion();
        const uint64_t transformVersion = scene.GetTransformVersion();
        const uint64_t materialVersion = scene.GetMaterialVersion();

        // O(1) dirty check: static frames skip entity traversal, InstanceData upload, and TLAS rebuild.
        const bool needTopologyRebuild = !m_pTLASBuffer || !m_pInstanceDataBuffer ||
                                         (m_cachedTopologyVersion != topologyVersion);
        const bool needInstanceUpdate = needTopologyRebuild ||
                                        (m_cachedMaterialVersion != materialVersion);
        const bool needTLASRebuild = needTopologyRebuild ||
                                     (m_cachedTransformVersion != transformVersion);

        if (needTopologyRebuild)
        {
            RebuildCachedMeshList();
            m_cachedTopologyVersion = topologyVersion;
        }

        if (m_cachedMeshEntities.empty())
            return;

        if (needInstanceUpdate)
        {
            UploadInstanceData();
            m_cachedMaterialVersion = materialVersion;
        }

        if (needTLASRebuild)
        {
            GenerateTLAS(m_cachedMeshEntities);
            m_cachedTransformVersion = transformVersion;
        }

        if (!m_pGlobalRootSig)
            CreateDXRRootSignature(m_pDevice->GetDevice());
        if (!m_pRTPSO)
        {
            ElysiaHelper::Log::Warn(
                "PSO precache miss: ray tracing state object 'DDGI Ray Tracing' compiled during the frame.");
            CreateRaytracingStateObject();
        }
        if (m_pRTPSO)
            BuildRaytracingShaderTable(m_cachedMeshEntities.size());

        if (!m_vertexBuffer->GetIsReady() || !m_indexBuffer->GetIsReady() || !m_pTLASBuffer || !
            m_pRayDataBuffer || !m_pCamera)
            return;

        UpdateScrollingVolume();
        ComputeRandomRotation();

        ClearScrolledProbes();
        GenerateRay();
        ProbeBlend();
        RelocateProbes();
        UpdateProbeStates();
    }

    void GIPass::UpdatePipeline()
    {
        if (!m_pMaterial)
            return;

        for (UINT i = 0; i < GI_PASS_COUNT; ++i)
        {
            std::vector<std::wstring> enableKeywords{};

            auto passID = PassID(i);
            auto& passData = m_pMaterial->GetPassData(passID);
            auto VariantManager = passData.pShader->GetVariantManager();
            passData.pCurrVariantData = &VariantManager->GetOrCompileVariantByNames(enableKeywords);

            // if (i == DDGI_SHADING)
            //     continue;

            passData.pPipelineStateObject =
                PSOManager::GetInstance().GetComputePipelineState(
                    m_pDevice,
                    m_pMaterial.get(),
                    passID);
        }

        // auto passID = PassID(DDGI_SHADING);
        // auto& passData = m_pMaterial->GetPassData(passID);
        // if (!passData.pPipelineStateObject)
        // {
        //     std::vector<std::wstring> enableKeywords{};
        //
        //     auto VariantManager = passData.pShader->GetVariantManager();
        //     passData.pCurrVariantData = &VariantManager->GetOrCompileVariantByNames(enableKeywords);
        //
        //     if (passData.pRootSignature == nullptr)
        //     {
        //         auto resourceMapping = PipelineResourceMapping();
        //         std::vector<DX12RootParameter*> rootParameters{};
        //         std::array<std::vector<D3D12_DESCRIPTOR_RANGE1>, NUM_RESOURCE_SPACES> desciptorRanges;
        //         auto resourceLayout = *passData.pCurrVariantData->pMeshResourceLayout;
        //         for (UINT currSpaceID = 0; currSpaceID < NUM_RESOURCE_SPACES; ++currSpaceID)
        //         {
        //             auto currSpace = resourceLayout.m_spaces[currSpaceID];
        //             if (!currSpace)
        //                 continue;
        //
        //             if (currSpace->IsPushConstantSpace() && (
        //                     currSpaceID == PER_MATERIAL_SPACE || currSpaceID == PER_OBJECT_SPACE))
        //             {
        //                 DX12RootParameter* rootParameter = new DX12RootParameter();
        //                 rootParameter->InitAsConstants(16, 0, currSpaceID, D3D12_SHADER_VISIBILITY_ALL);
        //
        //                 resourceMapping.m_PushConstantMappings[currSpaceID] = static_cast<UINT>(
        //                     rootParameters.size());
        //                 rootParameters.emplace_back(std::move(rootParameter));
        //                 continue; // 处理完常量后跳过后续 Table 处理
        //             }
        //
        //             std::vector<D3D12_DESCRIPTOR_RANGE1>& currDescriptorRange = desciptorRanges[
        //                 currSpaceID];
        //
        //             auto SRVs = currSpace->GetSRVs();
        //             auto UAVs = currSpace->GetUAVs();
        //
        //             if (currSpace->HasExpectedCBV())
        //             {
        //                 DX12RootParameter* rootParameter = new DX12RootParameter();
        //                 rootParameter->
        //                     InitAsConstantBufferView(0, D3D12_SHADER_VISIBILITY_ALL, currSpaceID);
        //
        //                 resourceMapping.m_CBVMappings[currSpaceID] = static_cast<UINT>(rootParameters.
        //                     size());
        //                 rootParameters.emplace_back(std::move(rootParameter));
        //             }
        //
        //             if (SRVs.empty() && UAVs.empty())
        //             {
        //                 continue;
        //             }
        //
        //             for (auto& uav : UAVs)
        //             {
        //                 D3D12_DESCRIPTOR_RANGE1 range{};
        //                 range.BaseShaderRegister = uav->m_bindingIndex;
        //                 range.NumDescriptors = 1;
        //                 range.OffsetInDescriptorsFromTableStart = static_cast<uint32_t>(currDescriptorRange.
        //                     size());
        //                 range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        //                 range.RegisterSpace = currSpaceID;
        //                 range.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE |
        //                               D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
        //
        //                 currDescriptorRange.push_back(range);
        //             }
        //
        //             // all of SRV Resource has one DESCRIPTOR RANGE which only has one descriptor
        //             for (auto& SRV : SRVs)
        //             {
        //                 D3D12_DESCRIPTOR_RANGE1 pDescriptorRange{};
        //                 pDescriptorRange.BaseShaderRegister = SRV->m_bindingIndex;
        //                 pDescriptorRange.NumDescriptors = 1;
        //                 pDescriptorRange.OffsetInDescriptorsFromTableStart = static_cast<UINT>(
        //                     currDescriptorRange.size());
        //                 pDescriptorRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        //                 pDescriptorRange.RegisterSpace = currSpaceID;
        //                 pDescriptorRange.Flags =
        //                     D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE |
        //                     D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
        //
        //                 currDescriptorRange.emplace_back(pDescriptorRange);
        //             }
        //
        //             DX12RootParameter* rootParameter = new DX12RootParameter();
        //             rootParameter->InitAsDescriptorTable(static_cast<UINT>(currDescriptorRange.size()),
        //                                                  currDescriptorRange.data(),
        //                                                  D3D12_SHADER_VISIBILITY_ALL);
        //
        //             resourceMapping.m_TableMappings[currSpaceID] = static_cast<UINT>(rootParameters.size());
        //             rootParameters.emplace_back(std::move(rootParameter));
        //         }
        //
        //         DX12RootParameter* rootParameter = new DX12RootParameter();
        //         rootParameter->InitAsShaderResourceView(0, PER_PASS_SPACE);
        //         rootParameters.emplace_back(rootParameter);
        //
        //         UINT numRootParamter = static_cast<UINT>(rootParameters.size());
        //         UINT numSampler = 0;
        //         DX12RootSignature* rootSignature = new DX12RootSignature(numRootParamter, numSampler);
        //
        //         m_pDevice->CreateRootParameters(rootSignature, rootParameters);
        //
        //         rootSignature->Init(m_pDevice->GetDevice(),
        //                             D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
        //                             D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED |
        //                             D3D12_ROOT_SIGNATURE_FLAG_SAMPLER_HEAP_DIRECTLY_INDEXED);
        //
        //         assert(rootSignature);
        //         assert(rootSignature->GetSignature());
        //
        //         passData.pRootSignature = std::unique_ptr<DX12RootSignature>(std::move(rootSignature));
        //         passData.resourceMapping = std::move(resourceMapping);
        //     }
        //
        //     D3D12_COMPUTE_PIPELINE_STATE_DESC PSODesc{};
        //     PSODesc.CS = D3D12_SHADER_BYTECODE
        //     {
        //         .pShaderBytecode = passData.pCurrVariantData->StageShaders.at(ShaderType::Compute).
        //                                     bytecode->GetBufferPointer(),
        //         .BytecodeLength = passData.pCurrVariantData->StageShaders.at(ShaderType::Compute).
        //                                    bytecode->GetBufferSize(),
        //     };
        //     PSODesc.pRootSignature = passData.pRootSignature->GetSignature();
        //
        //     auto pipelineStateObject = PSOManager::GetInstance().GetComputePipelineState(m_pDevice,
        //                                                                                  PSODesc,
        //                                                                                  passData.pRootSignature.get());
        //     if (pipelineStateObject != nullptr)
        //     {
        //         pipelineStateObject->m_pipelineResourceMapping = passData.resourceMapping;
        //         pipelineStateObject->m_rootSignature = passData.pRootSignature.get();
        //     }
        //
        //     passData.pPipelineStateObject = pipelineStateObject;
        // }

        if (!m_pCommandSignature)
        {
            D3D12_INDIRECT_ARGUMENT_DESC argDesc = {};
            argDesc.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
            D3D12_COMMAND_SIGNATURE_DESC sigDesc = {};
            sigDesc.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
            sigDesc.NumArgumentDescs = 1;
            sigDesc.pArgumentDescs = &argDesc;
            m_pDevice->GetDevice()->CreateCommandSignature(&sigDesc, nullptr, IID_PPV_ARGS(&m_pCommandSignature));
        }

        if (!m_pGlobalRootSig)
        {
            assert(m_DXRBlob && m_pDevice->GetDevice());
            CreateDXRRootSignature(m_pDevice->GetDevice());
        }
        if (!m_pRTPSO)
        {
            PSOManager::GetInstance().EnqueuePrecacheWork(
                [this]() { CreateRaytracingStateObject(); },
                "DDGI Ray Tracing");
        }

    }

    void GIPass::UpdateScrollingVolume()
    {
        const auto& giParam = UserData::GetInstance().GIParameter;
        const Vector3 nearSpacing(
            std::max(0.25f, giParam.probeSpacing.x),
            std::max(0.25f, giParam.probeSpacing.y),
            std::max(0.25f, giParam.probeSpacing.z));
        const float farScale = std::clamp(giParam.farCascadeScale, 2.0f, 5.0f);

        const std::array<Vector3, Cascade_Count> spacings =
        {
            nearSpacing,
            nearSpacing * farScale
        };

        const bool spacingChanged = !m_volumeInitialized ||
                                    std::abs(nearSpacing.x - m_prevProbeSpacing.x) > 1e-4f ||
                                    std::abs(nearSpacing.y - m_prevProbeSpacing.y) > 1e-4f ||
                                    std::abs(nearSpacing.z - m_prevProbeSpacing.z) > 1e-4f ||
                                    std::abs(farScale - m_prevFarCascadeScale) > 1e-4f;
        const bool modeChanged = !m_volumeInitialized || (giParam.followCamera != m_prevFollowCamera);

        m_gridSpacing = spacings[0];
        if (spacingChanged && m_pProbeRelocationLUTBuffer && m_pProbeRelocationLUTBuffer->GetMappedBuffer())
        {
            const auto lut = GenerateRelocationLUT(m_gridSpacing);
            memcpy(m_pProbeRelocationLUTBuffer->GetMappedBuffer(), lut.data(), sizeof(Vector4) * lut.size());
        }

        const Vector3 camPos = m_pCamera ? m_pCamera->GetPosition() : Vector3::Zero;
        Vector3 camFwdXZ = m_pCamera ? m_pCamera->GetForwardDir() : Vector3(0.f, 0.f, 1.f);
        camFwdXZ.y = 0.f;
        if (camFwdXZ.LengthSquared() > 1e-4f)
            camFwdXZ.Normalize();
        else
            camFwdXZ = Vector3::Zero;

        const bool manualOriginChanged =
            std::abs(giParam.probeGroupOrigin.x - m_prevManualOrigin.x) > 1e-4f ||
            std::abs(giParam.probeGroupOrigin.y - m_prevManualOrigin.y) > 1e-4f ||
            std::abs(giParam.probeGroupOrigin.z - m_prevManualOrigin.z) > 1e-4f;

        for (UINT c = 0; c < Cascade_Count; ++c)
        {
            const Vector3& spacing = spacings[c];
            const Vector3 halfExtent(
                static_cast<float>(Grid_Dimensions.x - 1) * spacing.x * 0.5f,
                static_cast<float>(Grid_Dimensions.y - 1) * spacing.y * 0.5f,
                static_cast<float>(Grid_Dimensions.z - 1) * spacing.z * 0.5f);

            Vector3 origin = Vector3::Zero;
            if (giParam.followCamera && m_pCamera)
            {
                // Bias the scrolling anchor slightly forward along horizontal view direction (+25%)
                // and upward (+20%) so probes cover tall buildings ahead instead of wasting half underground.
                const float forwardOffset = 0.25f * std::min(halfExtent.x, halfExtent.z);
                const float verticalOffset = 0.20f * halfExtent.y;
                const Vector3 anchorPos = camPos + camFwdXZ * forwardOffset + Vector3(0.f, verticalOffset, 0.f);

                if (spacingChanged || modeChanged)
                {
                    m_cascadeScrollOffsets[c] =
                    {
                        static_cast<int>(std::lround(anchorPos.x / spacing.x)),
                        static_cast<int>(std::lround(anchorPos.y / spacing.y)),
                        static_cast<int>(std::lround(anchorPos.z / spacing.z))
                    };
                    m_cascadeScrollDeltas[c] =
                    {
                        static_cast<int>(Grid_Dimensions.x),
                        static_cast<int>(Grid_Dimensions.y),
                        static_cast<int>(Grid_Dimensions.z)
                    };
                }
                else
                {
                    // Official RTXGI-DDGI 1-spacing deadzone hysteresis (prevents boundary oscillation).
                    const Vector3 volumeCenter(
                        static_cast<float>(m_cascadeScrollOffsets[c].x) * spacing.x,
                        static_cast<float>(m_cascadeScrollOffsets[c].y) * spacing.y,
                        static_cast<float>(m_cascadeScrollOffsets[c].z) * spacing.z);
                    const Vector3 delta = anchorPos - volumeCenter;

                    const int dx = (std::abs(delta.x) >= spacing.x) ? static_cast<int>(std::trunc(delta.x / spacing.x)) : 0;
                    const int dy = (std::abs(delta.y) >= spacing.y) ? static_cast<int>(std::trunc(delta.y / spacing.y)) : 0;
                    const int dz = (std::abs(delta.z) >= spacing.z) ? static_cast<int>(std::trunc(delta.z / spacing.z)) : 0;

                    m_cascadeScrollOffsets[c].x += dx;
                    m_cascadeScrollOffsets[c].y += dy;
                    m_cascadeScrollOffsets[c].z += dz;
                    m_cascadeScrollDeltas[c] = {dx, dy, dz};
                }

                const Vector3 volumeCenter(
                    static_cast<float>(m_cascadeScrollOffsets[c].x) * spacing.x,
                    static_cast<float>(m_cascadeScrollOffsets[c].y) * spacing.y,
                    static_cast<float>(m_cascadeScrollOffsets[c].z) * spacing.z);
                origin = volumeCenter - halfExtent;
            }
            else
            {
                // Manual mode: keep Cascade 1 centered on the same center as Cascade 0.
                const Vector3 nearHalfExtent(
                    static_cast<float>(Grid_Dimensions.x - 1) * spacings[0].x * 0.5f,
                    static_cast<float>(Grid_Dimensions.y - 1) * spacings[0].y * 0.5f,
                    static_cast<float>(Grid_Dimensions.z - 1) * spacings[0].z * 0.5f);
                const Vector3 manualCenter = giParam.probeGroupOrigin + nearHalfExtent;
                origin = (c == 0) ? giParam.probeGroupOrigin : (manualCenter - halfExtent);

                m_cascadeScrollOffsets[c] = {0, 0, 0};
                if (spacingChanged || modeChanged || manualOriginChanged)
                {
                    m_cascadeScrollDeltas[c] =
                    {
                        static_cast<int>(Grid_Dimensions.x),
                        static_cast<int>(Grid_Dimensions.y),
                        static_cast<int>(Grid_Dimensions.z)
                    };
                }
                else
                {
                    m_cascadeScrollDeltas[c] = {0, 0, 0};
                }
            }

            m_cascades[c].GridOrigin = Vector4(origin.x, origin.y, origin.z, 0.f);
            m_cascades[c].GridSpacing = Vector4(spacing.x, spacing.y, spacing.z, 0.f);
            m_cascades[c].ScrollOffsets = Vector4(static_cast<float>(m_cascadeScrollOffsets[c].x),
                                                  static_cast<float>(m_cascadeScrollOffsets[c].y),
                                                  static_cast<float>(m_cascadeScrollOffsets[c].z),
                                                  0.f);
            m_cascades[c].ScrollDelta = Vector4(static_cast<float>(m_cascadeScrollDeltas[c].x),
                                                static_cast<float>(m_cascadeScrollDeltas[c].y),
                                                static_cast<float>(m_cascadeScrollDeltas[c].z),
                                                0.f);
        }

        if (m_pCascadeDataBuffer && m_pCascadeDataBuffer->GetMappedBuffer())
        {
            memcpy(m_pCascadeDataBuffer->GetMappedBuffer(),
                   m_cascades.data(),
                   sizeof(DDGICascadeData) * Cascade_Count);
        }

        // Mirror Cascade 0 fields for legacy UI/diagnostic reads.
        m_gridOrigin = Vector3(m_cascades[0].GridOrigin.x, m_cascades[0].GridOrigin.y, m_cascades[0].GridOrigin.z);
        m_probeScrollOffsets = m_cascadeScrollOffsets[0];
        m_probeScrollDelta = m_cascadeScrollDeltas[0];

        m_volumeInitialized = true;
        m_prevFollowCamera = giParam.followCamera;
        m_prevFarCascadeScale = farScale;
        m_prevProbeSpacing = nearSpacing;
        m_prevManualOrigin = giParam.probeGroupOrigin;
    }

    void GIPass::ClearScrolledProbes()
    {
        bool anyCascadeScrolled = false;
        for (UINT c = 0; c < Cascade_Count; ++c)
        {
            if (m_cascadeScrollDeltas[c].x != 0 ||
                m_cascadeScrollDeltas[c].y != 0 ||
                m_cascadeScrollDeltas[c].z != 0)
            {
                anyCascadeScrolled = true;
                break;
            }
        }
        if (!anyCascadeScrolled)
            return;

        auto passID = CLEAR_SCROLLED_PROBES;
        auto passName = PassData[passID].Name.c_str();
        auto& passData = m_pMaterial->GetPassData(passID);
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = passData.pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(*m_pProbeOffsetBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(*m_pProbeStateBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(m_pIrradianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(m_pDistanceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_ProbeOffsetsIndex,
                                 m_pProbeOffsetBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_ProbeStatesIndex,
                                 m_pProbeStateBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_IrradianceTexIndex,
                                 m_pIrradianceRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_DistanceTexIndex,
                                 m_pDistanceRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CascadeDataBufferIndex,
                                 m_pCascadeDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_GridDimensions,
                                   Vector4(static_cast<float>(Grid_Dimensions.x),
                                           static_cast<float>(Grid_Dimensions.y),
                                           static_cast<float>(Grid_Dimensions.z),
                                           0.f),
                                   passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->Dispatch(Grid_Dimensions.x,
                                 Grid_Dimensions.y * Grid_Dimensions.z * Cascade_Count,
                                 1);
            m_pCommand->AddUAVBarrier(m_pProbeOffsetBuffer, false);
            m_pCommand->AddUAVBarrier(m_pProbeStateBuffer, false);
            m_pCommand->AddUAVBarrier(m_pIrradianceRT, false);
            m_pCommand->AddUAVBarrier(m_pDistanceRT, false);
        }
        constexpr D3D12_RESOURCE_STATES kShaderRead =
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        m_pCommand->AddBarrier(*m_pProbeOffsetBuffer, kShaderRead, false);
        m_pCommand->AddBarrier(*m_pProbeStateBuffer, kShaderRead, false);
        m_pCommand->AddBarrier(m_pIrradianceRT, kShaderRead, false);
        m_pCommand->AddBarrier(m_pDistanceRT, kShaderRead);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GI/") + passName).c_str());
    }

    void GIPass::InitProbeOffsetIndex()
    {
        static bool isInit = false;
        if (isInit)
            return;

        auto passID = RESET_PROBE_STATES;
        auto passName = PassData[passID].Name.c_str();
        auto& passData = m_pMaterial->GetPassData(passID);
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
            passID).pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);

        m_pCommand->AddBarrier(m_pProbeOffsetIndexRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_ProbeOffsetIndexTexIndex,
                                 m_pProbeOffsetIndexRT->GetResourceHeapIndex(),
                                 passID);

            SetSpaceResource(passData, PER_PASS_SPACE);
            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(m_pProbeOffsetIndexRT->GetWidth(), threadGroupSize.x),
                                 CeilDivide(m_pProbeOffsetIndexRT->GetHeight(), threadGroupSize.y),
                                 threadGroupSize.z);
        }
        m_pCommand->AddBarrier(m_pProbeOffsetIndexRT,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GI/") + passName).c_str());

        isInit = true;
    }
    void GIPass::ResetProbeStates()
    {
        auto passID = RESET_PROBE_STATES;
        auto passName = PassData[passID].Name.c_str();
        auto& passData = m_pMaterial->GetPassData(passID);
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
            passID).pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);

        m_pCommand->AddBarrier(*m_pProbeStateBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_ProbeStatesIndex,
                                 m_pProbeStateBuffer->GetResourceHeapIndex(),
                                 passID);

            SetSpaceResource(passData, PER_PASS_SPACE);
            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(Probe_Count, threadGroupSize.x),
                                 threadGroupSize.y,
                                 threadGroupSize.z);
        }
        m_pCommand->AddBarrier(*m_pProbeStateBuffer,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GI/") + passName).c_str());
    }
    void GIPass::UpdateProbeStates()
    {
        auto passID = UPDATE_PROBE_STATES;
        auto passName = PassData[passID].Name.c_str();
        auto& passData = m_pMaterial->GetPassData(passID);
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
            passID).pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(*m_pProbeStateBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetMatrix(ShaderIDs::viewMatrix, m_pCamera->GetViewMat(), passID);
            m_pMaterial->SetMatrix(ShaderIDs::viewMatrix_I, m_pCamera->GetViewMat().Invert(), passID);
            m_pMaterial->SetMatrix(ShaderIDs::projMatrix, m_pCamera->GetProjMat(), passID);
            m_pMaterial->SetMatrix(ShaderIDs::projMatrix_I, m_pCamera->GetProjMat().Invert(), passID);
            m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix,
                                   m_pCamera->GetViewMat() * m_pCamera->GetProjMat(),
                                   passID);
            m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix_I,
                                   (m_pCamera->GetViewMat() * m_pCamera->GetProjMat()).Invert(),
                                   passID);

            m_pMaterial->SetUINT(ShaderIDs::g_ProbeStatesIndex,
                                 m_pProbeStateBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_GIDataBufferIndex,
                                 m_pGIDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CascadeDataBufferIndex,
                                 m_pCascadeDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_GridDimensions,
                                   Vector4(static_cast<float>(Grid_Dimensions.x),
                                           static_cast<float>(Grid_Dimensions.y),
                                           static_cast<float>(Grid_Dimensions.z),
                                           0.f),
                                   passID);
            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(Probe_Count, threadGroupSize.x),
                                 threadGroupSize.y,
                                 threadGroupSize.z);
        }
        m_pCommand->AddBarrier(*m_pProbeStateBuffer,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GI/") + passName).c_str());
    }
    void GIPass::GenerateRay()
    {
        PIXHelper pix(m_pCommand->GetCommandList(), "Generate Ray");

        m_pCommand->GetCommandList()->SetPipelineState1(m_pRTPSO.Get());
        struct alignas(16)
        {
            Vector4 g_GridSpacing;
            Vector4 g_GridOrigin;
            Vector4 g_GridDimensions;
            Vector4 g_IrradianceTexSize;
            Vector4 g_DistanceTexSize;
            Vector4 g_RandomRotation;
            Vector4 g_ProbeScrollOffsets;
            Vector4 g_ProbeScrollDelta;

            uint g_RayDataBufferIndex;
            UINT g_IrradianceTexIndex;
            UINT g_DistanceTexIndex;
            UINT g_CascadeDataBufferIndex;

            UINT g_RelocationLUTIndex;
            UINT g_ProbeStatesIndex;
            float g_ProbeNormalBias;
            float g_ProbeViewBias;

            float g_DDGIEncodingGamma;
            UINT g_SkyboxTexIndex;
            UINT g_GIDataBufferIndex;
            UINT g_ProbeOffsetsIndex;
        } constantData;
        constexpr UINT constantSize = sizeof(constantData) / 4;
        static_assert(constantSize <= 48, "DXR root constants exceed root signature capacity (48 DWORDs)");

        if (!m_currHistoryIndex)
        {
            m_pPreReservoirBuffer = m_pReservoirBuffer0;
            m_pCurrReservoirBuffer = m_pReservoirBuffer1;
        }
        else
        {
            m_pPreReservoirBuffer = m_pReservoirBuffer1;
            m_pCurrReservoirBuffer = m_pReservoirBuffer0;
        }
        m_currHistoryIndex = (m_currHistoryIndex + 1) % 2;

        m_pCommand->AddBarrier(*m_pRayDataBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddBarrier(*m_pGIDataBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            assert(m_pGlobalRootSig != nullptr);
            m_pCommand->GetCommandList()->SetComputeRootSignature(m_pGlobalRootSig.Get());

            constantData =
            {
                .g_GridSpacing = Vector4(m_gridSpacing.x, m_gridSpacing.y, m_gridSpacing.z, 0.f),
                .g_GridOrigin = Vector4(m_gridOrigin.x, m_gridOrigin.y, m_gridOrigin.z, 0.f),
                .g_GridDimensions = Vector4(static_cast<float>(Grid_Dimensions.x),
                                            static_cast<float>(Grid_Dimensions.y),
                                            static_cast<float>(Grid_Dimensions.z),
                                            0.f),
                .g_IrradianceTexSize = GetScreenSize(m_pIrradianceRT->GetWidth(), m_pIrradianceRT->GetHeight()),
                .g_DistanceTexSize = GetScreenSize(m_pDistanceRT->GetWidth(), m_pDistanceRT->GetHeight()),
                .g_RandomRotation = m_RandomRotation,
                .g_ProbeScrollOffsets = m_cascades[0].ScrollOffsets,
                .g_ProbeScrollDelta = m_cascades[0].ScrollDelta,

                .g_RayDataBufferIndex = m_pRayDataBuffer->GetUAVResourceHeapIndex(),
                .g_IrradianceTexIndex = m_pIrradianceRT->GetResourceHeapIndex(),
                .g_DistanceTexIndex = m_pDistanceRT->GetResourceHeapIndex(),
                .g_CascadeDataBufferIndex = m_pCascadeDataBuffer->GetResourceHeapIndex(),

                .g_RelocationLUTIndex = m_pProbeRelocationLUTBuffer->GetResourceHeapIndex(),
                .g_ProbeStatesIndex = m_pProbeStateBuffer->GetResourceHeapIndex(),
                .g_ProbeNormalBias = UserData::GetInstance().GIParameter.normalBias,
                .g_ProbeViewBias = UserData::GetInstance().GIParameter.viewBias,

                .g_DDGIEncodingGamma = UserData::GetInstance().GIParameter.gamma,
                .g_SkyboxTexIndex = RenderPassResourceManager::GetInstance().Get<ShaderGlobalData>().skyboxTex.
                                                                             GetResourceHeapIndex(),
                .g_GIDataBufferIndex = m_pGIDataBuffer->GetUAVResourceHeapIndex(),
                .g_ProbeOffsetsIndex = m_pProbeOffsetBuffer->GetResourceHeapIndex()
            };

            UINT rootParameterIndex = 0;
            m_pCommand->GetCommandList()->SetComputeRoot32BitConstants(
                rootParameterIndex ++,
                constantSize,
                &constantData,
                0);
            m_pCommand->GetCommandList()->
                        SetComputeRootConstantBufferView(rootParameterIndex ++,
                                                         RenderResource::GetInstance().
                                                         GetPerFrameBindResourceSpace(
                                                             m_pDevice->GetFrameID())->
                                                         GetDynamicCBV());

            m_pCommand->GetCommandList()->SetComputeRootShaderResourceView(
                rootParameterIndex ++,
                m_pTLASBuffer->GetGPUAddress());
            m_pCommand->GetCommandList()->SetComputeRootShaderResourceView(
                rootParameterIndex ++,
                m_pInstanceDataBuffer->GetGPUAddress());
            // m_pCommand->GetCommandList()->SetComputeRootShaderResourceView(
            //     rootParameterIndex ++,
            //     m_pProbeOffsetBuffer->GetGPUAddress());
            m_pCommand->GetCommandList()->SetComputeRootShaderResourceView(
                rootParameterIndex ++,
                m_pProbeStateBuffer->GetGPUAddress());
            m_pCommand->GetCommandList()->SetComputeRootShaderResourceView(
                rootParameterIndex ++,
                m_pProbeRelocationLUTBuffer->GetGPUAddress());

            D3D12_DISPATCH_RAYS_DESC dispatchDesc = {};
            dispatchDesc.Width = Probe_Count;
            dispatchDesc.Height = Rays_Per_Probe;
            dispatchDesc.Depth = 1;
            dispatchDesc.RayGenerationShaderRecord = m_stbHelper.GetRayGenRange();
            dispatchDesc.MissShaderTable = m_stbHelper.GetMissRange();
            dispatchDesc.HitGroupTable = m_stbHelper.GetHitGroupRange();
            m_pCommand->GetCommandList()->DispatchRays(&dispatchDesc);
            m_pCommand->AddUAVBarrier(m_pRayDataBuffer, false);
            m_pCommand->AddUAVBarrier(m_pGIDataBuffer, false);
        }
        m_pCommand->AddBarrier(*m_pGIDataBuffer,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               false);
        m_pCommand->AddBarrier(*m_pRayDataBuffer,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), "GI/Generate Ray");
    }
    void GIPass::ResetCounterBuffer()
    {
        // auto passID = PassID(RESET_COUNTER);
        // auto& passData = m_pMaterial->GetPassData(passID);
        // auto passName = PassData[passID].Name.c_str();
        // PIXHelper pix(m_pCommand->GetCommandList(), passName);
        //
        // PipelineInfo pipelineStateData{};
        // pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
        //     passID).pPipelineStateObject;
        // m_pCommand->SetPipeline(pipelineStateData);
        // SetSpaceResource(passData, PER_FRAME_SPACE);
        //
        // m_pCommand->AddBarrier(*m_pCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        // {
        //     m_pMaterial->SetUInt(ShaderIDs::g_GlobalCounterBufferIndex,
        //                          m_pCounterBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     SetSpaceResource(passData, PER_PASS_SPACE);
        //
        //     m_pCommand->Dispatch(1, 1, 1);
        //     m_pCommand->AddUAVBarrier(m_pCounterBuffer, false);
        // }
        // m_pCommand->AddBarrier(*m_pCounterBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), passName);
    }
    void GIPass::CalcCompactedRay()
    {
        // auto passID = PassID(RAY_COMPACTION);
        // auto& passData = m_pMaterial->GetPassData(passID);
        // auto passName = PassData[passID].Name.c_str();
        // PIXHelper pix(m_pCommand->GetCommandList(), passName);
        //
        // PipelineInfo pipelineStateData{};
        // pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
        //     passID).pPipelineStateObject;
        // m_pCommand->SetPipeline(pipelineStateData);
        // SetSpaceResource(passData, PER_FRAME_SPACE);
        //
        // m_pCommand->AddBarrier(*m_pCounterBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        // m_pCommand->AddBarrier(*m_pCompactedRayDataBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        // {
        //     m_pMaterial->SetUInt(ShaderIDs::g_SourceRayDataBufferIndex,
        //                          m_pRayDataBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_CompactedRayBufferIndex,
        //                          m_pCompactedRayDataBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_CompactedIndicesBufferIndex,
        //                          m_pCompactedRayIndexBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_GlobalCounterBufferIndex,
        //                          m_pCounterBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_IndirectArgsBufferIndex,
        //                          m_pIndirectArgsBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_ProbeStatesIndex,
        //                          m_pProbeStateBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_GIDataBufferIndex,
        //                          m_pGIDataBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_ProbeOffsetIndexTexIndex,
        //                          m_pProbeOffsetIndexRT->GetResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_RelocationLUTIndex,
        //                          m_pProbeRelocationLUTBuffer->GetResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetFloat4(ShaderIDs::g_GridOrigin,
        //                            Vector4(m_gridOrigin.x, m_gridOrigin.y, m_gridOrigin.z, 0.f),
        //                            passID);
        //     m_pMaterial->SetFloat4(ShaderIDs::g_GridSpacing,
        //                            Vector4(m_gridSpacing.x, m_gridSpacing.y, m_gridSpacing.z, 0.f),
        //                            passID);
        //     m_pMaterial->SetFloat4(ShaderIDs::g_GridDimensions,
        //                            Vector4(Grid_Dimensions.x,
        //                                    Grid_Dimensions.y,
        //                                    Grid_Dimensions.z,
        //                                    0.f),
        //                            passID);
        //     SetSpaceResource(passData, PER_PASS_SPACE);
        //
        //     auto threadGroupSize = passData.GetKernelThreadGroupSizes();
        //     m_pCommand->Dispatch(CeilDivide(Probe_Count * Rays_Per_Probe, threadGroupSize.x),
        //                          threadGroupSize.y,
        //                          threadGroupSize.z);
        //     m_pCommand->AddUAVBarrier(m_pCompactedRayDataBuffer, false);
        //     m_pCommand->AddUAVBarrier(m_pCounterBuffer, false);
        // }
        // m_pCommand->AddBarrier(*m_pCounterBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // m_pCommand->AddBarrier(*m_pCompactedRayDataBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
        // m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), passName);
    }
    void GIPass::CalcIndirectArgs()
    {
        // auto passID = PassID(CALC_INDIRECT_ARGS);
        // auto& passData = m_pMaterial->GetPassData(passID);
        // auto passName = PassData[passID].Name.c_str();
        // PIXHelper pix(m_pCommand->GetCommandList(), passName);
        //
        // PipelineInfo pipelineStateData{};
        // pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
        //     passID).pPipelineStateObject;
        // m_pCommand->SetPipeline(pipelineStateData);
        // SetSpaceResource(passData, PER_FRAME_SPACE);
        //
        // m_pCommand->AddBarrier(*m_pIndirectArgsBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        // {
        //     m_pMaterial->SetUInt(ShaderIDs::g_GlobalCounterBufferIndex,
        //                          m_pCounterBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_IndirectArgsBufferIndex,
        //                          m_pIndirectArgsBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     SetSpaceResource(passData, PER_PASS_SPACE);
        //
        //     m_pCommand->Dispatch(1, 1, 1);
        //     m_pCommand->AddUAVBarrier(m_pIndirectArgsBuffer, false);
        // }
        // m_pCommand->AddBarrier(*m_pIndirectArgsBuffer,
        //                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), passName);
    }
    void GIPass::CalcIrradiance()
    {
        // auto passID = PassID(DDGI_SHADING);
        // auto& passData = m_pMaterial->GetPassData(passID);
        // auto passName = PassData[passID].Name.c_str();
        // PIXHelper pix(m_pCommand->GetCommandList(), passName);
        //
        // PipelineInfo pipelineStateData{};
        // pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
        //     passID).pPipelineStateObject;
        // m_pCommand->SetPipeline(pipelineStateData);
        // SetSpaceResource(passData, PER_FRAME_SPACE);
        //
        // //m_pCommand->AddBarrier(*m_pIndirectArgsBuffer, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, false);
        // m_pCommand->AddBarrier(*m_pGIDataBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        // {
        //     m_pMaterial->SetMatrix(ShaderIDs::viewMatrix, m_pCamera->GetViewMat(), passID);
        //     m_pMaterial->SetMatrix(ShaderIDs::viewMatrix_I, m_pCamera->GetViewMat().Invert(), passID);
        //     m_pMaterial->SetMatrix(ShaderIDs::projMatrix, m_pCamera->GetProjMat(), passID);
        //     m_pMaterial->SetMatrix(ShaderIDs::projMatrix_I, m_pCamera->GetProjMat().Invert(), passID);
        //     m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix,
        //                            m_pCamera->GetViewMat() * m_pCamera->GetProjMat(),
        //                            passID);
        //     m_pMaterial->SetMatrix(ShaderIDs::viewProjMatrix_I,
        //                            (m_pCamera->GetViewMat() * m_pCamera->GetProjMat()).Invert(),
        //                            passID);
        //
        //     m_pMaterial->SetFloat4(ShaderIDs::g_GridOrigin,
        //                            Vector4(m_gridOrigin.x, m_gridOrigin.y, m_gridOrigin.z, 0.f),
        //                            passID);
        //     m_pMaterial->SetFloat4(ShaderIDs::g_GridSpacing,
        //                            Vector4(m_gridSpacing.x, m_gridSpacing.y, m_gridSpacing.z, 0.f),
        //                            passID);
        //     m_pMaterial->SetFloat4(ShaderIDs::g_GridDimensions,
        //                            Vector4(Grid_Dimensions.x,
        //                                    Grid_Dimensions.y,
        //                                    Grid_Dimensions.z,
        //                                    0.f),
        //                            passID);
        //
        //     m_pMaterial->SetFloat4(ShaderIDs::g_IrradianceTexSize,
        //                            GetScreenSize(m_pIrradianceRT->GetWidth(), m_pIrradianceRT->GetHeight()),
        //                            passID);
        //     m_pMaterial->SetFloat4(ShaderIDs::g_DistanceTexSize,
        //                            GetScreenSize(m_pDistanceRT->GetWidth(), m_pDistanceRT->GetHeight()),
        //                            passID);
        //
        //     m_pMaterial->SetUInt(ShaderIDs::g_RayDataBufferIndex,
        //                          m_pRayDataBuffer->GetUAVResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_ProbeStatesIndex,
        //                          m_pProbeStateBuffer->GetResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_ProbeOffsetIndexTexIndex,
        //                          m_pProbeOffsetIndexRT->GetResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_RelocationLUTIndex,
        //                          m_pProbeRelocationLUTBuffer->GetResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_IrradianceTexIndex,
        //                          m_pIrradianceRT->GetResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_DistanceTexIndex,
        //                          m_pDistanceRT->GetResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_GIDataBufferIndex,
        //                          m_pGIDataBuffer->GetResourceHeapIndex(),
        //                          passID);
        //     /*m_pMaterial->SetUInt(ShaderIDs::g_CompactedRayBufferIndex,
        //                          m_pCompactedRayDataBuffer->GetResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_CompactedIndicesBufferIndex,
        //                          m_pCompactedRayIndexBuffer->GetResourceHeapIndex(),
        //                          passID);
        //     m_pMaterial->SetUInt(ShaderIDs::g_GlobalCounterBufferIndex,
        //                          m_pCounterBuffer->GetResourceHeapIndex(),
        //                          passID);*/
        //
        //     m_pMaterial->SetFloat(ShaderIDs::g_ProbeNormalBias, UserData::GetInstance().GIParameter.normalBias, passID);
        //     m_pMaterial->SetFloat(ShaderIDs::g_ProbeViewBias, UserData::GetInstance().GIParameter.viewBias, passID);
        //     m_pMaterial->SetFloat(ShaderIDs::g_DDGIEncodingGamma,
        //                           UserData::GetInstance().GIParameter.gamma,
        //                           passID);
        //     SetSpaceResource(passData, PER_PASS_SPACE);
        //
        //     m_pCommand->GetCommandList()->SetComputeRootShaderResourceView(2, m_pTLASBuffer->GetGPUAddress());
        //
        //     /*m_pCommand->GetCommandList()->ExecuteIndirect(m_pCommandSignature,
        //                                                   1,
        //                                                   m_pIndirectArgsBuffer->GetResource(),
        //                                                   0,
        //                                                   nullptr,
        //                                                   0
        //         );*/
        //     auto threadGroupSize = passData.GetKernelThreadGroupSizes();
        //     m_pCommand->Dispatch(CeilDivide(Probe_Count * Rays_Per_Probe, threadGroupSize.x),
        //                          threadGroupSize.y,
        //                          threadGroupSize.z);
        //     m_pCommand->AddUAVBarrier(m_pGIDataBuffer, false);
        // }
        // m_pCommand->AddBarrier(*m_pGIDataBuffer,
        //                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), passName);
    }

    void GIPass::ClearProbeOffset()
    {
        // static bool hasClear = false;
        //
        // auto passID = CLEAR_PROBE_OFFSET_PASS;
        // auto passName = PassData[passID].Name.c_str();
        // auto& passData = m_pMaterial->GetPassData(passID);
        // PIXHelper pix(m_pCommand->GetCommandList(), passName);
        //
        // PipelineInfo pipelineStateData{};
        // pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
        //     passID).pPipelineStateObject;
        // m_pCommand->SetPipeline(pipelineStateData);
        //
        // m_pCommand->AddBarrier(*m_pProbeOffsetBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        // {
        //     m_pMaterial->SetUInt(ShaderIDs::g_ProbeOffsetsIndex,
        //                          m_pProbeOffsetBuffer->GetResourceHeapIndex());
        //     SetSpaceResource(passData, PER_PASS_SPACE);
        //
        //     auto threadGroupSize = passData.GetKernelThreadGroupSizes();
        //     m_pCommand->Dispatch(CeilDivide(Probe_Count, threadGroupSize.x),
        //                          threadGroupSize.y,
        //                          threadGroupSize.z);
        // }
        // m_pCommand->AddBarrier(*m_pProbeOffsetBuffer,
        //                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        //
        // hasClear = true;
        // m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), passName);
    }
    void GIPass::RelocateProbes()
    {
        auto passID = RELOCATE_PROBES_PASS;
        auto passName = PassData[passID].Name.c_str();
        auto& passData = m_pMaterial->GetPassData(passID);
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
            passID).pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(*m_pProbeOffsetBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_ProbeOffsetsIndex,
                                 m_pProbeOffsetBuffer->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_GIDataBufferIndex,
                                 m_pGIDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CascadeDataBufferIndex,
                                 m_pCascadeDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_RandomRotation,
                                   m_RandomRotation,
                                   passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_GridDimensions,
                                   Vector4(static_cast<float>(Grid_Dimensions.x),
                                           static_cast<float>(Grid_Dimensions.y),
                                           static_cast<float>(Grid_Dimensions.z),
                                           0.f),
                                   passID);

            SetSpaceResource(passData, PER_PASS_SPACE);

            auto threadGroupSize = passData.GetKernelThreadGroupSizes();
            m_pCommand->Dispatch(CeilDivide(Probe_Count, threadGroupSize.x),
                                 threadGroupSize.y,
                                 threadGroupSize.z);
            m_pCommand->AddUAVBarrier(m_pProbeOffsetBuffer, false);
        }
        m_pCommand->AddBarrier(*m_pProbeOffsetBuffer,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GI/") + passName).c_str());
    }
    void GIPass::ProbeBlend()
    {
        ProbeBlendIrradiance();
        ProbeBlendDepth();
    }
    void GIPass::ProbeBlendIrradiance()
    {
        auto passID = PROBE_IRRADIANCE_BLENDING;
        auto passName = PassData[passID].Name.c_str();
        auto& passData = m_pMaterial->GetPassData(passID);
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
            passID).pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(m_pIrradianceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_RayDataBufferIndex,
                                 m_pRayDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_IrradianceTexIndex,
                                 m_pIrradianceRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_DistanceTexIndex,
                                 m_pDistanceRT->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_GIDataBufferIndex,
                                 m_pGIDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_ProbeStatesIndex,
                                 m_pProbeStateBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CascadeDataBufferIndex,
                                 m_pCascadeDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_RandomRotation, m_RandomRotation, passID);
            m_pMaterial->SetFloat(ShaderIDs::g_DDGIBlendWeight,
                                  UserData::GetInstance().GIParameter.blendWeight,
                                  passID);
            m_pMaterial->SetFloat(ShaderIDs::g_ProbeIrradianceThreshold,
                                  UserData::GetInstance().GIParameter.probeIrradianceThreshold,
                                  passID);
            m_pMaterial->SetFloat(ShaderIDs::g_ProbeBrightnessThreshold,
                                  UserData::GetInstance().GIParameter.probeBrightnessThreshold,
                                  passID);
            m_pMaterial->SetFloat(ShaderIDs::g_DDGIEncodingGamma,
                                  UserData::GetInstance().GIParameter.gamma,
                                  passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_GridDimensions,
                                   Vector4(static_cast<float>(Grid_Dimensions.x),
                                           static_cast<float>(Grid_Dimensions.y),
                                           static_cast<float>(Grid_Dimensions.z),
                                           0.f),
                                   passID);

            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->Dispatch(Grid_Dimensions.x,
                                 Grid_Dimensions.y * Grid_Dimensions.z * Cascade_Count,
                                 1);
            m_pCommand->AddUAVBarrier(m_pIrradianceRT, false);
        }
        m_pCommand->AddBarrier(m_pIrradianceRT,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GI/") + passName).c_str());
    }
    void GIPass::ProbeBlendDepth()
    {
        auto passID = PROBE_DEPTH_BLENDING;
        auto passName = PassData[passID].Name.c_str();
        auto& passData = m_pMaterial->GetPassData(passID);
        PIXHelper pix(m_pCommand->GetCommandList(), passName);

        PipelineInfo pipelineStateData{};
        pipelineStateData.m_pipelineStateObject = m_pMaterial->GetPassData(
            passID).pPipelineStateObject;
        m_pCommand->SetPipeline(pipelineStateData);
        SetSpaceResource(passData, PER_FRAME_SPACE);

        m_pCommand->AddBarrier(m_pDistanceRT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            m_pMaterial->SetUINT(ShaderIDs::g_RayDataBufferIndex,
                                 m_pRayDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_IrradianceTexIndex,
                                 m_pIrradianceRT->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_DistanceTexIndex,
                                 m_pDistanceRT->GetUAVResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_GIDataBufferIndex,
                                 m_pGIDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_ProbeStatesIndex,
                                 m_pProbeStateBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetUINT(ShaderIDs::g_CascadeDataBufferIndex,
                                 m_pCascadeDataBuffer->GetResourceHeapIndex(),
                                 passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_RandomRotation, m_RandomRotation, passID);
            m_pMaterial->SetFloat(ShaderIDs::g_DDGIBlendWeight,
                                  UserData::GetInstance().GIParameter.blendWeight,
                                  passID);
            m_pMaterial->SetFloat(ShaderIDs::g_ProbeIrradianceThreshold,
                                  UserData::GetInstance().GIParameter.probeIrradianceThreshold,
                                  passID);
            m_pMaterial->SetFloat(ShaderIDs::g_ProbeBrightnessThreshold,
                                  UserData::GetInstance().GIParameter.probeBrightnessThreshold,
                                  passID);
            m_pMaterial->SetFloat(ShaderIDs::g_DDGIEncodingGamma,
                                  UserData::GetInstance().GIParameter.gamma,
                                  passID);
            m_pMaterial->SetFloat4(ShaderIDs::g_GridDimensions,
                                   Vector4(static_cast<float>(Grid_Dimensions.x),
                                           static_cast<float>(Grid_Dimensions.y),
                                           static_cast<float>(Grid_Dimensions.z),
                                           0.f),
                                   passID);

            SetSpaceResource(passData, PER_PASS_SPACE);

            m_pCommand->Dispatch(Grid_Dimensions.x,
                                 Grid_Dimensions.y * Grid_Dimensions.z * Cascade_Count,
                                 1);
            m_pCommand->AddUAVBarrier(m_pDistanceRT, false);
        }
        m_pCommand->AddBarrier(m_pDistanceRT,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

        m_pGPUTimer->GetTimeStamp(m_pCommand->GetCommandList(), (std::string("GI/") + passName).c_str());
    }

    void GIPass::GenerateTLAS(const std::vector<Entity*>& entities)
    {
        const UINT64 entityCount = entities.size();
        if (!entityCount)
            return;

        // Reuse persistent instance desc array (no per-rebuild heap allocation or unused string copies).
        m_tlasInstanceDescs.resize(entityCount);
        m_AABBDatas.clear();
        m_AABBDatas.reserve(entityCount);
        for (UINT64 i = 0; i < entityCount; ++i)
        {
            Entity* entity = entities[i];
            entity->UpdateWorldAABB();
            const auto aabb = entity->GetWorldAABB();
            m_AABBDatas.emplace_back(AABBData
            {
                .Min = aabb.Center - aabb.Extents,
                .Max = aabb.Center + aabb.Extents,
            });

            auto& desc = m_tlasInstanceDescs[i];
            desc.InstanceMask = 0xFF;
            // BLAS has one geometry; InstanceID() + GeometryIndex() lands directly on this entity.
            desc.InstanceID = static_cast<UINT>(i);
            desc.InstanceContributionToHitGroupIndex = static_cast<UINT>(i);
            desc.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_NONE;

            const auto entityWorld_M = entity->transform.GetWorldMatrix();
            for (int row = 0; row < 3; ++row)
            {
                for (int col = 0; col < 4; ++col)
                {
                    desc.Transform[row][col] = entityWorld_M.m[row][col];
                }
            }
            desc.AccelerationStructure = entity->GetBLASBuffer()->GetGPUAddress();
        }

        if (m_pStaticAABBDataBuffer)
        {
            const size_t aabbCopyCount = std::min(m_AABBDatas.size(),
                                                  static_cast<size_t>(Max_RenderItem_Count));
            memcpy(m_pStaticAABBDataBuffer->GetMappedBuffer(),
                   m_AABBDatas.data(),
                   sizeof(AABBData) * aabbCopyCount);
        }

        const size_t bufferSize = sizeof(D3D12_RAYTRACING_INSTANCE_DESC) * entityCount;

        if (!m_pTLASUploadBuffer || m_pTLASUploadBuffer->GetResourceDesc().Width < bufferSize)
        {
            BufferManager::GetInstance().DestoryBuffer(m_pTLASUploadBuffer);
            m_pTLASUploadBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"DXR TLAS Instance Upload Buffer",
                .stride = sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
                .size = bufferSize,
                .viewFlags = GPUResourceFlags::None,
                .accessFlags = BufferAccessFlags::HostWritable,
                .isRawAccess = false,
                .InitData = m_tlasInstanceDescs.data(),
            });
        }
        else
        {
            memcpy(m_pTLASUploadBuffer->GetMappedBuffer(), m_tlasInstanceDescs.data(), bufferSize);
        }

        // 获取 TLAS Prebuild Info
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS buildInputs =
        {
            .Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL,
            .Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE,
            .NumDescs = UINT(entityCount),
            .DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY,
            .InstanceDescs = m_pTLASUploadBuffer->GetGPUAddress()
        };
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO prebuildInfo = {};
        m_pDevice5->GetRaytracingAccelerationStructurePrebuildInfo(&buildInputs, &prebuildInfo);

        // 分配 TLAS 结果和 Scratch 空间
        if (!m_pTLASBuffer || m_pTLASBuffer->GetResourceDesc().Width < prebuildInfo.
            ResultDataMaxSizeInBytes)
        {
            BufferManager::GetInstance().DestoryBuffer(m_pTLASBuffer);
            m_pTLASBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"DXR TLAS Result Buffer",
                .size = prebuildInfo.ResultDataMaxSizeInBytes,
                .viewFlags = GPUResourceFlags::UAV,
                .accessFlags = BufferAccessFlags::GPUOnly,
                .isRawAccess = true,
                .isAccelerationStructure = true
            });
        }

        if (!m_pTLASScratchBuffer || m_pTLASScratchBuffer->GetResourceDesc().Width < prebuildInfo.
            ScratchDataSizeInBytes)
        {
            BufferManager::GetInstance().DestoryBuffer(m_pTLASScratchBuffer);
            m_pTLASScratchBuffer = BufferManager::GetInstance().CreateBuffer(BufferCreationDesc
            {
                .name = L"DXR TLAS Scratch Buffer",
                .size = prebuildInfo.ScratchDataSizeInBytes,
                .viewFlags = GPUResourceFlags::UAV,
                .accessFlags = BufferAccessFlags::GPUOnly,
                .isRawAccess = true
            });
        }

        m_pCommand->AddBarrier(*m_pTLASScratchBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
        m_pCommand->AddUAVBarrier(m_pTLASScratchBuffer);
        m_pCommand->FlushBarrier();

        // Build
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC buildDesc =
        {
            .DestAccelerationStructureData = m_pTLASBuffer->GetGPUAddress(),
            .Inputs = buildInputs,
            .ScratchAccelerationStructureData = m_pTLASScratchBuffer->GetGPUAddress(),
        };
        m_pCommand->GetCommandList()->BuildRaytracingAccelerationStructure(&buildDesc, 0, nullptr);
        m_pCommand->AddUAVBarrier(m_pTLASBuffer);
        m_pCommand->FlushBarrier();
    }

    ComPtr<IDxcBlob> GIPass::CompileRaytracingLibrary(const std::wstring& fileName)
    {
        m_tempStrings.clear();
        m_tempStrings.reserve(20);
        ComPtr<IDxcUtils> pUtils;
        ComPtr<IDxcCompiler3> pCompiler;
        ThrowIfFailed(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&pUtils)));
        ThrowIfFailed(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&pCompiler)));

        ComPtr<IDxcIncludeHandler> pIncludeHandler;
        ThrowIfFailed(pUtils->CreateDefaultIncludeHandler(&pIncludeHandler));

        WCHAR assetsPath[512];
        ElysiaHelper::GetAssetsPath(assetsPath, _countof(assetsPath));
        auto path = ElysiaHelper::GetAssetFullPath(assetsPath, fileName.c_str());

        // 1. 读取文件内容
        ComPtr<IDxcBlobEncoding> pSource;
        ThrowIfFailed(pUtils->LoadFile(path.c_str(), nullptr, &pSource));

        auto shaderDir = std::filesystem::path(assetsPath).wstring();
        shaderDir += L"\\Shaders";

        // 2. 设置编译参数
        // DXR 必须使用 lib_6_x profile
        std::vector<LPCWSTR> arguments;
        arguments.push_back(L"-Od");
        arguments.push_back(L"-Zi");
        arguments.push_back(L"-Qembed_debug");
        arguments.push_back(L"-Qstrip_reflect");
        arguments.push_back(L"-T");
        arguments.push_back(L"lib_6_6");
        auto addInclude = [&](const std::wstring& relPath)
        {
            m_tempStrings.emplace_back(L"-I" + shaderDir + relPath);
            arguments.push_back(m_tempStrings.back().c_str());
        };
        addInclude(L"");
        addInclude(L"\\public");
        addInclude(L"\\private");
        arguments.push_back(L"-Fd");
        arguments.push_back(L".\\");
        arguments.push_back(L"-Zpr"); // 强制序数排列 (可选)
        arguments.push_back(L"-Zss"); // 建立源码摘要
        // arguments.push_back(L"-fspv-extension=SPV_KHR_non_semantic_info");

        DxcBuffer sourceBuffer;
        sourceBuffer.Ptr = pSource->GetBufferPointer();
        sourceBuffer.Size = pSource->GetBufferSize();
        sourceBuffer.Encoding = DXC_CP_UTF8;

        std::vector<std::wstring> argumentStrings;
        argumentStrings.reserve(arguments.size());
        for (LPCWSTR argument : arguments)
            argumentStrings.emplace_back(argument != nullptr ? argument : L"");
        ElysiaCore::ShaderBytecodeLookup lookup;
        lookup.source = sourceBuffer.Ptr;
        lookup.sourceSize = sourceBuffer.Size;
        lookup.shaderName = fileName;
        lookup.arguments = &argumentStrings;
        std::vector<uint8_t> cachedObject;
        std::vector<uint8_t> cachedReflection;
        if (ElysiaCore::ShaderBytecodeCache::Get().TryGet(lookup, cachedObject, cachedReflection))
        {
            ComPtr<IDxcBlobEncoding> cachedBlob;
            ThrowIfFailed(pUtils->CreateBlob(cachedObject.data(),
                                             static_cast<UINT32>(cachedObject.size()),
                                             DXC_CP_ACP,
                                             &cachedBlob));
            return cachedBlob;
        }

        // 3. 执行编译
        ComPtr<IDxcResult> pResults;
        auto hr = (pCompiler->Compile(&sourceBuffer,
                                      arguments.data(),
                                      (uint32_t)arguments.size(),
                                      pIncludeHandler.Get(),
                                      IID_PPV_ARGS(&pResults)));
        if (FAILED(hr))
        {
            std::wstring hrmsg = FormatHrMessage(hr);
            std::wostringstream oss;
            oss << L"HRESULT: 0x" << std::hex << hr << L" (" << hrmsg << L")\n";
            // also try to get any error text returned in pResults (sometimes present even if Compile returned failure)
            if (pResults)
            {
                ComPtr<IDxcBlobUtf8> pErrors;
                if (SUCCEEDED(
                    pResults->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&pErrors), nullptr)) && pErrors
                    && pErrors->GetStringLength() > 0)
                {
                    oss << L"Compiler errors/warnings:\n" << (const char*)pErrors->
                        GetStringPointer() << L"\n";
                }
            }
            ThrowRuntimeError(
                std::string("DXC compile call failed: ") + WstringToString(oss.str()));
        }

        // 4. 检查错误
        ComPtr<IDxcBlobUtf8> pErrors;
        pResults->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&pErrors), nullptr);
        if (pErrors != nullptr && pErrors->GetStringLength() != 0)
            wprintf(L"Warnings and Errors:\n%S\n", pErrors->GetStringPointer());

        HRESULT hrStatus;
        pResults->GetStatus(&hrStatus);
        if (FAILED(hrStatus))
        {
            wprintf(L"Compilation Failed\n");
        }

        ComPtr<IDxcBlob> pShader = nullptr;
        ComPtr<IDxcBlobUtf16> pShaderName = nullptr;
        pResults->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&pShader), nullptr);
        if (pShader != nullptr)
        {
            ComPtr<IDxcBlob> pReflectionData;
            pResults->GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(&pReflectionData), nullptr);
            ElysiaCore::ShaderBytecodeCache::Get().Put(
                lookup,
                pShader->GetBufferPointer(),
                pShader->GetBufferSize(),
                pReflectionData != nullptr ? pReflectionData->GetBufferPointer() : nullptr,
                pReflectionData != nullptr ? pReflectionData->GetBufferSize() : 0);
        }
        if (pShader != nullptr)
        {
            FILE* fp = NULL;

            /*_wfopen_s(&fp, pShaderName->GetStringPointer(), L"wb");
            fwrite(pShader->GetBufferPointer(), pShader->GetBufferSize(), 1, fp);
            fclose(fp);*/

            std::cout << "Shader compiled successfully. Size: " << pShader->GetBufferSize() <<
                " bytes" << std::endl;
            std::cout << "Shader compiled successfully. Adress: " << pShader->GetBufferPointer() <<
                std::endl;
        }

        //
        // Save pdb.
        //
        ComPtr<IDxcBlob> pPDB = nullptr;
        ComPtr<IDxcBlobUtf16> pPDBName = nullptr;
        pResults->GetOutput(DXC_OUT_PDB, IID_PPV_ARGS(&pPDB), &pPDBName);
        if (pPDB != nullptr && pPDBName != nullptr)
        {
            std::wstring pdbPath = pPDBName->GetStringPointer();
            std::wstring fullPdbPath = assetsPath + pdbPath;

            // 如果路径包含文件夹，确保文件夹存在
            FILE* fp = NULL;
            _wfopen_s(&fp, fullPdbPath.c_str(), L"wb");
            if (fp)
            {
                fwrite(pPDB->GetBufferPointer(), pPDB->GetBufferSize(), 1, fp);
                fclose(fp);

                // 打印一下路径，确认它是不是在 .exe 旁边
                std::wcout << L"PDB saved to: " << fullPdbPath << std::endl;
            }
        }

        ComPtr<IDxcBlob> pHash = nullptr;
        pResults->GetOutput(DXC_OUT_SHADER_HASH, IID_PPV_ARGS(&pHash), nullptr);
        if (pHash != nullptr && pHash->GetBufferSize() >= 16)
        {
            wprintf(L"Hash: ");
            DxcShaderHash* pHashBuf = (DxcShaderHash*)pHash->GetBufferPointer();
            for (int i = 0; i < _countof(pHashBuf->HashDigest); i ++)
                wprintf(L"%.2x", pHashBuf->HashDigest[i]);
            wprintf(L"\n");
        }

        ComPtr<IDxcBlob> pHashDigestBlob = nullptr;
        ComPtr<IDxcBlob> pDebugDxilContainer = nullptr;
        if (SUCCEEDED(pUtils->GetPDBContents(pPDB.Get(), &pHashDigestBlob, &pDebugDxilContainer)))
        {
            // This API returns the raw hash digest, rather than a DxcShaderHash structure.
            // This will be the same as the DxcShaderHash::HashDigest returned from
            // IDxcResult::GetOutput(DXC_OUT_SHADER_HASH, ...).
            wprintf(L"Hash from PDB: ");
            const BYTE* pHashDigest = (const BYTE*)pHashDigestBlob->GetBufferPointer();
            assert(pHashDigestBlob->GetBufferSize() == 16); // hash digest is always 16 bytes.
            for (int i = 0; i < pHashDigestBlob->GetBufferSize(); i ++)
                wprintf(L"%.2x", pHashDigest[i]);
            wprintf(L"\n");

            // The pDebugDxilContainer blob will contain a DxilContainer formatted
            // binary, but with different parts than the pShader blob retrieved
            // earlier.
            // The parts in this container will vary depending on debug options and
            // the compiler version.
            // This blob is not meant to be directly interpreted by an application.
        }

        assert(pShader);
        return pShader;
    }
    void GIPass::CreateRaytracingStateObject()
    {
        if (m_pRTPSO)
            return;

        CD3DX12_STATE_OBJECT_DESC pipelineDesc(D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE);

        D3D12_SHADER_BYTECODE rayGenBytecode =
        {
            .pShaderBytecode = m_DXRBlob->GetBufferPointer(),
            .BytecodeLength = m_DXRBlob->GetBufferSize()
        };

        auto lib = pipelineDesc.CreateSubobject<CD3DX12_DXIL_LIBRARY_SUBOBJECT>();
        D3D12_SHADER_BYTECODE libBytecode = rayGenBytecode;
        lib->SetDXILLibrary(&libBytecode);
        lib->DefineExport(L"GenerateRayMain");
        lib->DefineExport(L"RayMiss");
        lib->DefineExport(L"ShadowMiss");
        lib->DefineExport(L"RayClosestHit");

        // 创建 Hit Group 子对象
        auto opaqueHitGroup = pipelineDesc.CreateSubobject<CD3DX12_HIT_GROUP_SUBOBJECT>();
        // 必须匹配 HLSL 中 [shader("closesthit")] 标注的函数名
        opaqueHitGroup->SetClosestHitShaderImport(L"RayClosestHit");
        // 给这个 Hit Group 取一个名字，后续用于 GetShaderIdentifier
        opaqueHitGroup->SetHitGroupExport(L"OpaqueHitGroup");
        // 指定几何体类型为三角形
        opaqueHitGroup->SetHitGroupType(D3D12_HIT_GROUP_TYPE_TRIANGLES);

        auto shaderConfig = pipelineDesc.CreateSubobject<
            CD3DX12_RAYTRACING_SHADER_CONFIG_SUBOBJECT>();
        uint32_t maxPayloadSize = 64;
        uint32_t maxAttributeSize = 8; // float2 barycentrics
        shaderConfig->Config(maxPayloadSize, maxAttributeSize);

        auto pipelineConfig = pipelineDesc.CreateSubobject<
            CD3DX12_RAYTRACING_PIPELINE_CONFIG_SUBOBJECT>();
        pipelineConfig->Config(2);

        auto globalRootSig = pipelineDesc.CreateSubobject<
            CD3DX12_GLOBAL_ROOT_SIGNATURE_SUBOBJECT>();
        globalRootSig->SetRootSignature(m_pGlobalRootSig.Get());

        ElysiaHelper::ThrowIfFailed(
            m_pDevice5->CreateStateObject(pipelineDesc, IID_PPV_ARGS(&m_pRTPSO)));
    }

    void GIPass::BuildRaytracingShaderTable(size_t entityCount)
    {
        if (!m_pRTPSO || entityCount == 0)
            return;
        if (m_raytracingSbtReady && m_sbtHitGroupCapacity >= entityCount)
            return;

        if (m_raytracingSbtReady)
        {
            // Wait for in-flight frames before replacing the existing SBT GPU resource.
            m_pDevice->WaitForIdle();
            m_stbHelper.Clear();
        }

        ComPtr<ID3D12StateObjectProperties> raytracingProperties;
        ElysiaHelper::ThrowIfFailed(m_pRTPSO.As(&raytracingProperties));

        m_stbHelper.AddRayGen(raytracingProperties->GetShaderIdentifier(L"GenerateRayMain"));
        m_stbHelper.AddMiss(raytracingProperties->GetShaderIdentifier(L"RayMiss"));
        m_stbHelper.AddMiss(raytracingProperties->GetShaderIdentifier(L"ShadowMiss"));
        for (size_t hitGroupIndex = 0; hitGroupIndex < entityCount; ++hitGroupIndex)
            m_stbHelper.AddHitGroup(raytracingProperties->GetShaderIdentifier(L"OpaqueHitGroup"));

        m_stbHelper.Build(m_pDevice->GetDevice(), m_pRTPSO.Get());
        m_sbtHitGroupCapacity = entityCount;
        m_raytracingSbtReady = true;
    }
    void GIPass::CreateDXRRootSignature(ID3D12Device* pDevice)
    {
        // 1. 定义根参数：对于 Bindless 方案，我们通常只需要“根常量 (Root Constants)”
        // 用来传递诸如 g_RayDataUAVIndex 或 DDGI 配置结构体的索引
        CD3DX12_ROOT_PARAMETER1 rootParameters[6];

        // 假设我们需要 16 个 32位常量 (比如一个 ViewProj 矩阵或一组索引)
        UINT rootParameterIndex = 0;
        rootParameters[rootParameterIndex ++].InitAsConstants(48, 0, 2);
        rootParameters[rootParameterIndex ++].InitAsConstantBufferView(0, PER_FRAME_SPACE);

        UINT SRVIndex = 0;
        rootParameters[rootParameterIndex ++].InitAsShaderResourceView(SRVIndex ++, 0);
        rootParameters[rootParameterIndex ++].InitAsShaderResourceView(SRVIndex ++, 0);
        rootParameters[rootParameterIndex ++].InitAsShaderResourceView(SRVIndex ++, 0);
        rootParameters[rootParameterIndex ++].InitAsShaderResourceView(SRVIndex ++, 0);

        auto samplerDescs = GenerateSampler();
        CD3DX12_STATIC_SAMPLER_DESC staticSamplers[NUM_SAMPLER_DESCRIPTORS];
        for (UINT i = 0; i < NUM_SAMPLER_DESCRIPTORS; ++i)
        {
            // CD3DX12_STATIC_SAMPLER_DESC 的构造函数支持直接传入常见的参数
            staticSamplers[i].Init(
                i,
                // shaderRegister: 对应 HLSL 中的 s0, s1, s2...
                samplerDescs[i].Filter,
                samplerDescs[i].AddressU,
                samplerDescs[i].AddressV,
                samplerDescs[i].AddressW,
                samplerDescs[i].MipLODBias,
                samplerDescs[i].MaxAnisotropy,
                samplerDescs[i].ComparisonFunc,
                D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK,
                // 静态采样器对边界色有特殊枚举限制
                samplerDescs[i].MinLOD,
                samplerDescs[i].MaxLOD,
                D3D12_SHADER_VISIBILITY_ALL // DXR 通常使用 ALL
                );
        }

        // 2. 核心标志位：必须包含直接索引堆的标志
        D3D12_ROOT_SIGNATURE_FLAGS rsFlags =
            D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED |
            D3D12_ROOT_SIGNATURE_FLAG_SAMPLER_HEAP_DIRECTLY_INDEXED;

        CD3DX12_VERSIONED_ROOT_SIGNATURE_DESC rsDesc;
        rsDesc.Init_1_1(_countof(rootParameters),
                        rootParameters,
                        NUM_SAMPLER_DESCRIPTORS,
                        staticSamplers,
                        rsFlags);

        // 3. 序列化并创建
        ComPtr<ID3DBlob> signature;
        ComPtr<ID3DBlob> error;
        HRESULT hr = D3D12SerializeVersionedRootSignature(&rsDesc, &signature, &error);

        if (FAILED(hr))
        {
            if (error)
            {
                OutputDebugStringA((char*)error->GetBufferPointer());
            }
            return;
        }

        ElysiaHelper::ThrowIfFailed(pDevice->CreateRootSignature(
            0,
            signature->GetBufferPointer(),
            signature->GetBufferSize(),
            IID_PPV_ARGS(&m_pGlobalRootSig)));
    }
    std::vector<D3D12_SAMPLER_DESC> GIPass::GenerateSampler()
    {
        std::vector<D3D12_SAMPLER_DESC> samplerDescs(NUM_SAMPLER_DESCRIPTORS);
        for (size_t i = 0; i < NUM_SAMPLER_DESCRIPTORS; ++i)
        {
            samplerDescs[0].BorderColor[0] =
                samplerDescs[0].BorderColor[1] =
                samplerDescs[0].BorderColor[2] = samplerDescs[0].BorderColor[3] = 0.0f;
            samplerDescs[i].MipLODBias = 0;
            samplerDescs[i].MaxAnisotropy = 16;
            samplerDescs[i].ComparisonFunc = D3D12_COMPARISON_FUNC_NONE;
            samplerDescs[i].MinLOD = 0;
            samplerDescs[i].MaxLOD = D3D12_FLOAT32_MAX;
        }
        UINT samplerIndex = 0;
        samplerDescs[samplerIndex].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        samplerDescs[samplerIndex].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerDescs[samplerIndex].AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerDescs[samplerIndex].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        //rootSignature->InitStaticSamplers(samplerIndex, samplerDescs[samplerIndex], shaderVisibility);
        samplerIndex ++;

        samplerDescs[samplerIndex].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        samplerDescs[samplerIndex].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerDescs[samplerIndex].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerDescs[samplerIndex].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        //rootSignature->InitStaticSamplers(samplerIndex, samplerDescs[samplerIndex], shaderVisibility);
        samplerIndex ++;

        samplerDescs[samplerIndex].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samplerDescs[samplerIndex].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerDescs[samplerIndex].AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerDescs[samplerIndex].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        //rootSignature->InitStaticSamplers(samplerIndex, samplerDescs[samplerIndex], shaderVisibility);
        samplerIndex ++;

        samplerDescs[samplerIndex].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samplerDescs[samplerIndex].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerDescs[samplerIndex].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerDescs[samplerIndex].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        //rootSignature->InitStaticSamplers(samplerIndex, samplerDescs[samplerIndex], shaderVisibility);
        samplerIndex ++;

        samplerDescs[samplerIndex].Filter = D3D12_FILTER_ANISOTROPIC;
        samplerDescs[samplerIndex].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerDescs[samplerIndex].AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerDescs[samplerIndex].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        //rootSignature->InitStaticSamplers(samplerIndex, samplerDescs[samplerIndex], shaderVisibility);
        samplerIndex ++;

        samplerDescs[samplerIndex].Filter = D3D12_FILTER_ANISOTROPIC;
        samplerDescs[samplerIndex].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerDescs[samplerIndex].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerDescs[samplerIndex].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerDescs[samplerIndex].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        //rootSignature->InitStaticSamplers(samplerIndex, samplerDescs[samplerIndex], shaderVisibility);
        samplerIndex ++;

        samplerDescs[samplerIndex].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        samplerDescs[samplerIndex].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerDescs[samplerIndex].AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerDescs[samplerIndex].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerDescs[samplerIndex].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        //rootSignature->InitStaticSamplers(samplerIndex, samplerDescs[samplerIndex], shaderVisibility);
        samplerIndex ++;

        samplerDescs[samplerIndex].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        samplerDescs[samplerIndex].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerDescs[samplerIndex].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerDescs[samplerIndex].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerDescs[samplerIndex].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        //rootSignature->InitStaticSamplers(samplerIndex, samplerDescs[samplerIndex], shaderVisibility);
        samplerIndex ++;

        return samplerDescs;
    }

    void GIPass::ComputeRandomRotation()
    {
        static std::mt19937 gen(std::random_device{}());
        static std::uniform_real_distribution<float> dist(0.0f, 1.0f);
        auto GetRandomFloat = [&]()
        {
            return dist(gen);
        };

        // 基于 James Arvo 的算法生成 3 个均匀分布的随机变量 
        float u1 = 2.0f * 3.14159265f * GetRandomFloat();
        float u2 = 2.0f * 3.14159265f * GetRandomFloat();
        float u3 = GetRandomFloat();

        float cos1 = cosf(u1);
        float sin1 = sinf(u1);
        float cos2 = cosf(u2);
        float sin2 = sinf(u2);

        float sq3 = 2.f * sqrtf(u3 * (1.f - u3));
        float s2 = 2.f * u3 * sin2 * sin2 - 1.f;
        float c2 = 2.f * u3 * cos2 * cos2 - 1.f;
        float sc = 2.f * u3 * sin2 * cos2;

        // 随机旋转矩阵
        Matrix rotationMatrix = Matrix::Identity;

        rotationMatrix._11 = cos1 * c2 - sin1 * sc;
        rotationMatrix._12 = sin1 * c2 + cos1 * sc;
        rotationMatrix._13 = sq3 * cos2;

        rotationMatrix._21 = cos1 * sc - sin1 * s2;
        rotationMatrix._22 = sin1 * sc + cos1 * s2;
        rotationMatrix._23 = sq3 * sin2;

        rotationMatrix._31 = cos1 * (sq3 * cos2) - sin1 * (sq3 * sin2);
        rotationMatrix._32 = sin1 * (sq3 * cos2) + cos1 * (sq3 * sin2);
        rotationMatrix._33 = 1.f - 2.f * u3;

        m_RandomRotation = Quaternion::CreateFromRotationMatrix(rotationMatrix);
    }

    Vector3 GetFibonacciDir(int i)
    {
        int dirIndex = i % 64;
        float b = (sqrt(5.0f) * 0.5f + 0.5f) - 1.0f;
        float phi = 2.0f * 3.14159265f * b;
        float theta = phi * dirIndex;
        float cosPhi = 1.0f - (float(dirIndex) + 0.5f) / 64.0f * 2.0f;
        float sinPhi = sqrt(std::max(0.0f, 1.0f - cosPhi * cosPhi));
        Vector3 dir(cos(theta) * sinPhi, cosPhi, sin(theta) * sinPhi);

        return dir;
    }
    float GetDistScale(int i)
    {
        // 分配 4 种不同的距离权重
        int distStep = i / 64; // 0, 1, 2, 3
        float distScale = (distStep + 1) / 4.0f;

        return distScale;
    }
    std::vector<Vector4> GenerateRelocationLUT(Vector3 probeSpacing)
    {
        std::vector<Vector4> lut(256);
        const auto maxOffset = probeSpacing * 0.45f; // 限制在半个网格内，防止越界 

        // 第一项通常设为 (0,0,0)，代表“不偏移” 
        lut[0] = Vector4(0, 0, 0, 0);

        for (int i = 1; i < 256; ++i)
        {
            // 使用斐波那契球面算法生成 64 个方向 
            auto dir = GetFibonacciDir(i);
            float distScale = GetDistScale(i);

            Vector3 finalOffset = dir * maxOffset * distScale;

            lut[i] = Vector4(finalOffset.x, finalOffset.y, finalOffset.z, 0.0f);
        }
        return lut;
    }
}