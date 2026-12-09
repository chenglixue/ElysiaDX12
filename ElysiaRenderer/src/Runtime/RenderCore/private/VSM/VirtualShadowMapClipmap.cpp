#include "stdafx.h"
#include "src/Runtime/RenderCore/public/VSM/VirtualShadowMapClipmap.h"

#include <cmath>
#include <cstdint>
#include "Editor/public/UserData.h"
#include "Programs/public/Math.h"
#include "Runtime/RenderCore/public/DX12Camera.h"
#include "Runtime/RenderCore/public/DX12Light.h"

namespace ElysiaRenderer
{
    using namespace ElysiaHelper;

    static Vector3 ComputeStableLightUp(const Vector3& lightDir, const Vector3& previousUp)
    {
        Vector3 up = previousUp - lightDir * previousUp.Dot(lightDir);
        if (up.LengthSquared() < 1.e-6f)
            up = std::abs(lightDir.y) < 0.99f ? Vector3::UnitY : Vector3::UnitX;
        up.Normalize();
        return up;
    }

    FVirtualShadowMapClipmapConfig FVirtualShadowMapClipmapConfig::GetGlobal()
    {
        const auto& vsmParam = UserData::GetInstance().vsmParameter;

        return FVirtualShadowMapClipmapConfig
        {
            .FirstLevel = ClampVSMFirstLevel(vsmParam.firstLevel),
            .ClipmapCount = ClampVSMClipmapCount(vsmParam.clipmapCount),
            .DimPages = GetVSMDimPages(vsmParam.virtualPageDim),
            .ResolutionLodBias = vsmParam.resolutionLodBias,
            .MinZHalfRange = MathHelper::Max(vsmParam.minZHalfRange, 10.0f),
        };
    }

    FVirtualShadowMapClipmap::FVirtualShadowMapClipmap(const DX12Camera& camera,
                                                       const DX12Light& mainLight,
                                                       FVirtualShadowMap& virtualShadowMap,
                                                       const FVirtualShadowMapClipmapConfig& clipmapConfig)
        : m_config(clipmapConfig)
    {
        Update(camera, mainLight, virtualShadowMap, clipmapConfig);
    }

    void FVirtualShadowMapClipmap::Update(const DX12Camera& camera,
                                          const DX12Light& mainLight,
                                          FVirtualShadowMap& virtualShadowMap,
                                          const FVirtualShadowMapClipmapConfig& clipmapConfig)
    {
        m_config = clipmapConfig;

        const auto firstLevel = m_config.FirstLevel;
        const auto levelCount = m_config.ClipmapCount;
        const auto dimPages = m_config.DimPages;
        const auto minZHalfRange = m_config.MinZHalfRange;

        virtualShadowMap.Configure(firstLevel,
                                   levelCount,
                                   dimPages,
                                   virtualShadowMap.PhysPoolPagesPerAxis);

        Vector3 lightDir = mainLight.GetLightDir();
        lightDir.Normalize();
        m_lightUp = ComputeStableLightUp(lightDir, m_lightUp);

        m_worldToLightView = Matrix::CreateLookAt(-lightDir, Vector3::Zero, m_lightUp);
        m_lightViewToWorld = m_worldToLightView.Invert();
        const Vector3 camPosLS = Vector3::Transform(camera.GetPosition(), m_worldToLightView);

        const UINT virtualRes = dimPages * VSM_PAGE_SIZE;
        const int64_t snapStepPages =
            static_cast<int64_t>(MathHelper::Max(dimPages / VSM_CLIPMAP_RADII_PER_LEVEL, 1u));

        m_levelData.resize(levelCount);

        for (UINT i = 0; i < levelCount; ++i)
        {
            const int absoluteLevel = firstLevel + static_cast<int>(i);
            const float levelRadius = GetLevelRadius(static_cast<float>(absoluteLevel));

            const float halfLevelDim = 2.0f * levelRadius;
            const float fullLevelDim = 2.0f * halfLevelDim;
            const float pageWorldSize = fullLevelDim / static_cast<float>(dimPages);
            const float texelWorldSize = fullLevelDim / static_cast<float>(virtualRes);
            const float snapStepWorld = static_cast<float>(snapStepPages) * pageWorldSize;

            // + 0.5：Round
            const int64_t snapX = static_cast<int64_t>(
                std::floor(static_cast<double>(camPosLS.x) / static_cast<double>(snapStepWorld) + 0.5));
            const int64_t snapY = static_cast<int64_t>(
                std::floor(static_cast<double>(camPosLS.y) / static_cast<double>(snapStepWorld) + 0.5));

            const float centerX = static_cast<float>(snapX) * snapStepWorld;
            const float centerY = static_cast<float>(snapY) * snapStepWorld;
            const float zHalfRange = MathHelper::Max(minZHalfRange, levelRadius * 4.0f);

            const float nearZ = camPosLS.z - zHalfRange;
            const float farZ = camPosLS.z + zHalfRange;
            const Matrix viewToClip = Matrix::CreateOrthographicOffCenter(
                centerX - halfLevelDim,
                centerX + halfLevelDim,
                centerY - halfLevelDim,
                centerY + halfLevelDim,
                nearZ,
                farZ);

            FLevelData& level = m_levelData[i];
            level.AbsoluteLevel = absoluteLevel;
            level.LevelRadius = levelRadius;
            level.HalfLevelDim = halfLevelDim;
            level.TexelWorldSize = texelWorldSize;
            level.ZHalfRange = zHalfRange;
            level.WorldCenter = Vector3::Transform(
                Vector3(centerX, centerY, camPosLS.z),
                m_lightViewToWorld);
            level.ViewToClip = viewToClip;
            level.WorldToClip = m_worldToLightView * viewToClip;
        }
    }

    void FVirtualShadowMapClipmap::FillCascadeData(std::vector<VSMCascadeData>& outCascades) const
    {
        outCascades.resize(m_levelData.size());
        for (size_t i = 0; i < m_levelData.size(); ++i)
        {
            const FLevelData& ld = m_levelData[i];
            outCascades[i].LightViewProj = ld.WorldToClip;
            outCascades[i].WorldCenterAndRadius = Vector4(
                ld.WorldCenter.x,
                ld.WorldCenter.y,
                ld.WorldCenter.z,
                ld.LevelRadius);
            outCascades[i].PageOffsetAndBias = Vector4(0.0f, 0.0f, ld.TexelWorldSize, ld.ZHalfRange);
        }
    }

    float FVirtualShadowMapClipmap::GetLevelRadius(float absoluteLevel)
    {
        return std::pow(2.0f, absoluteLevel + 1.0f);
    }
}