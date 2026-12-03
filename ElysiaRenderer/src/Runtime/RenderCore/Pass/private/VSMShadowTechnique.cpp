#include "stdafx.h"
#include "../public/VSMShadowTechnique.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "Editor/public/UserData.h"
#include "Programs/public/PIXHelper.h"
#include "Runtime/Core/public/DX12GraphicsContext.h"
#include "Runtime/Engine/public/FrameContext.h"
#include "Runtime/RenderCore/public/BufferManager.h"
#include "Runtime/RenderCore/public/DX12Camera.h"
#include "Runtime/RenderCore/public/DX12Light.h"
#include "Runtime/RenderCore/public/LightManager.h"
#include "Runtime/RenderCore/public/RenderTargetManager.h"
#include "Runtime/RenderCore/public/RenderTexture.h"

namespace ElysiaRenderer
{
    using namespace ElysiaHelper;

    namespace
    {
        Vector3 ComputeStableLightUp(const Vector3& lightDir, const Vector3& previousUp)
        {
            Vector3 up = previousUp - lightDir * previousUp.Dot(lightDir);
            if (up.LengthSquared() < 1.e-6f)
                up = std::abs(lightDir.y) < 0.99f ? Vector3::UnitY : Vector3::UnitX;
            up.Normalize();
            return up;
        }
    }

    VSMShadowTechnique::~VSMShadowTechnique()
    {
        Deactivate();
    }

    void VSMShadowTechnique::Activate(ElysiaCore::DX12Device* pDevice)
    {
        assert(pDevice != nullptr);
        m_pDevice = pDevice;
        AllocateResources();
        UpdatePipeline();
    }

    void VSMShadowTechnique::Deactivate()
    {
        ReleaseResources();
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
            desiredClipmapCount == m_clipmapCount &&
            desiredDimPages == m_dimPages &&
            desiredPoolPagesX == m_physPoolPagesX)
        {
            return;
        }

        ReleaseResources();
        AllocateResources();
        UpdatePipeline();
    }

    void VSMShadowTechnique::UpdatePipeline()
    {
    }

    void VSMShadowTechnique::AllocateResources()
    {
        const auto& vsmParam = UserData::GetInstance().vsmParameter;
        m_clipmapCount = ClampVSMClipmapCount(vsmParam.clipmapCount);
        m_dimPages = GetVSMDimPages(vsmParam.virtualPageDim);
        m_physPoolPagesX = GetVSMPhysicalPoolPagesPerAxis(vsmParam.physicalPool);
        m_maxPhysPages = m_physPoolPagesX * m_physPoolPagesX;

        const UINT64 pageTableWidth = m_dimPages;
        const UINT64 pageTableHeight = static_cast<UINT64>(m_dimPages) * m_clipmapCount;
        const UINT64 physPoolResolution = static_cast<UINT64>(m_physPoolPagesX) * kVSMPageSize;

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

        m_cascades.assign(m_clipmapCount, VSMCascadeData{});
        m_prevSnapCoords.assign(m_clipmapCount, Int64Point{});
        m_bHasPrevSnap = false;

        char logBuf[256];
        std::snprintf(
            logBuf,
            sizeof(logBuf),
            "[VSM] Allocated resources: Clipmaps=%u, PageTable=%ux%u, PhysicalPool=%ux%u (%u pages).\n",
            m_clipmapCount,
            static_cast<UINT>(pageTableWidth),
            static_cast<UINT>(pageTableHeight),
            static_cast<UINT>(physPoolResolution),
            static_cast<UINT>(physPoolResolution),
            m_maxPhysPages);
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
        m_prevSnapCoords.clear();
        m_bHasPrevSnap = false;
    }

    void VSMShadowTechnique::UpdateClipmaps(const DX12Camera& camera, const DX12Light& mainLight)
    {
        if (!m_pCascadeBuffer || m_cascades.empty())
            return;

        const auto& vsmParam = UserData::GetInstance().vsmParameter;
        const float firstLevelRadius = std::max(vsmParam.firstLevelRadius, 0.5f);
        const float minZHalfRange = std::max(vsmParam.minZHalfRange, 10.0f);

        Vector3 lightDir = mainLight.GetLightDir();
        lightDir.Normalize();
        m_lightUp = ComputeStableLightUp(lightDir, m_lightUp);

        // Matches DX12Shadow.cpp coordinate convention (left-handed, Standard-Z: near 0.0, far 1.0).
        const Matrix lightViewMat = Matrix::CreateLookAt(-lightDir, Vector3::Zero, m_lightUp);
        const Matrix lightViewInv = lightViewMat.Invert();
        const Vector3 camPosLS = Vector3::Transform(camera.GetPosition(), lightViewMat);

        const UINT virtualRes = m_dimPages * kVSMPageSize;
        for (UINT c = 0; c < m_clipmapCount; ++c)
        {
            const float radius = firstLevelRadius * static_cast<float>(1u << c);
            const float pageWorldSize = (2.0f * radius) / static_cast<float>(m_dimPages);
            const float texelWorldSize = (2.0f * radius) / static_cast<float>(virtualRes);

            // Snap each clipmap center to an integer virtual page boundary in light space so
            // cross-frame camera movement shifts cached pages by exact integer page offsets.
            const int64_t snapX = static_cast<int64_t>(std::floor(camPosLS.x / pageWorldSize));
            const int64_t snapY = static_cast<int64_t>(std::floor(camPosLS.y / pageWorldSize));

            const float centerX = static_cast<float>(snapX) * pageWorldSize;
            const float centerY = static_cast<float>(snapY) * pageWorldSize;
            const float zHalfRange = std::max(minZHalfRange, radius * 4.0f);

            const float nearZ = camPosLS.z - zHalfRange;
            const float farZ = camPosLS.z + zHalfRange;
            const Matrix lightProjMat = Matrix::CreateOrthographicOffCenter(
                centerX - radius,
                centerX + radius,
                centerY - radius,
                centerY + radius,
                nearZ,
                farZ);

            const Vector3 snappedCenterWS = Vector3::Transform(
                Vector3(centerX, centerY, camPosLS.z),
                lightViewInv);

            int64_t pageDeltaX = 0;
            int64_t pageDeltaY = 0;
            if (m_bHasPrevSnap && c < m_prevSnapCoords.size())
            {
                pageDeltaX = m_prevSnapCoords[c].x - snapX;
                pageDeltaY = m_prevSnapCoords[c].y - snapY;
            }
            m_prevSnapCoords[c] = {snapX, snapY};

            m_cascades[c].LightViewProj = lightViewMat * lightProjMat;
            m_cascades[c].WorldCenterAndRadius = Vector4(
                snappedCenterWS.x,
                snappedCenterWS.y,
                snappedCenterWS.z,
                radius);
            m_cascades[c].PageOffsetAndBias = Vector4(
                static_cast<float>(pageDeltaX),
                static_cast<float>(pageDeltaY),
                texelWorldSize,
                zHalfRange);
        }

        m_bHasPrevSnap = true;

        memcpy(m_pCascadeBuffer->GetMappedBuffer(),
               m_cascades.data(),
               m_cascades.size() * sizeof(VSMCascadeData));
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

        // Next M0 passes (ClearTables -> MarkPages -> AllocatePages -> ClearPhysicalPages ->
        // VSMDepthWrite -> VSMProject) will populate m_pPageTableRT / m_pPageRequestRT /
        // m_pPhysicalPoolRT and write ctx.pShadowMaskRT. Until then, output a clean lit mask.
        if (ctx.clearShadowMaskToLit)
        {
            ctx.clearShadowMaskToLit(ctx.pShadowMaskRT);
        }

        if (ctx.pGPUTimer)
        {
            ctx.pGPUTimer->GetTimeStamp(ctx.pCommand->GetCommandList(), "Shadow/VSM");
        }
    }
}
