#include "stdafx.h"
#include "src/Runtime/RenderCore/public/VSM/VirtualShadowMapClipmap.h"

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
        const auto& VSMParam = UserData::GetInstance().vsmParameter;

        return FVirtualShadowMapClipmapConfig
        {
            .FirstLevel = ClampVSMFirstLevel(VSMParam.firstLevel),
            .ClipmapCount = ClampVSMClipmapCount(VSMParam.clipmapCount),
        };
    }

    FVirtualShadowMapClipmap::FVirtualShadowMapClipmap(const DX12Camera& camera,
                                                       const DX12Light& mainLight,
                                                       FVirtualShadowMap& virtualShadowMap,
                                                       const FVirtualShadowMapClipmapConfig& ClipmapConfig)
    {
        const auto& vsmParam = UserData::GetInstance().vsmParameter;
        const int firstLevel = ClampVSMFirstLevel(ClipmapConfig.FirstLevel);
        const float minZHalfRange = MathHelper::Max(vsmParam.minZHalfRange, 10.0f);

        Vector3 lightUp = Vector3::UnitY;

        const UINT virtualRes = VSM_MAX_RESOLUTION_XY;
        const int64_t snapStepPages = static_cast<int64_t>(MathHelper::Max(VSM_DIM_PAGES / 4u, 1u));
        const UINT LevelCount = ClipmapConfig.ClipmapCount;

        for (UINT i = 0; i < LevelCount; ++i)
        {
            const UINT CurrLevel = firstLevel + i;
            const float CurrRadius = GetLevelRadius(CurrLevel);

            Vector3 lightDir = mainLight.GetLightDir();
            lightDir.Normalize();
            lightUp = ComputeStableLightUp(lightDir, lightUp);

            const Matrix lightViewMat = Matrix::CreateLookAt(-lightDir, Vector3::Zero, lightUp);
            const Matrix lightViewInv = lightViewMat.Invert();
            const Vector3 camPosLS = Vector3::Transform(camera.GetPosition(), lightViewMat);

            const float halfLevelDim = 2.f * CurrRadius;

        }

    }

    float FVirtualShadowMapClipmap::GetLevelRadius(float AbsoluteLevel)
    {
        return std::pow(2.0f, AbsoluteLevel + 1.0f);
    }
}