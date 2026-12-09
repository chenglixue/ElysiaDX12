#pragma once

#include <vector>
#include "Programs/public/Helper.h"
#include "src/Runtime/RenderCore/public/VSM/FVirtualShadowMap.h"
#include "src/Runtime/RenderCore/public/VSM/VirtualShadowMapDefinitions.h"

namespace ElysiaRenderer
{
    class DX12Light;
    class DX12Camera;

    struct FVirtualShadowMapClipmapConfig
    {
        static FVirtualShadowMapClipmapConfig GetGlobal();

        int FirstLevel = 2;
        UINT ClipmapCount = 4u;
        UINT DimPages = VSM_DEFAULT_DIM_PAGES;
        float ResolutionLodBias = 0.0f;
        float MinZHalfRange = 150.0f;

        int GetLastLevel() const noexcept
        {
            return FirstLevel + static_cast<int>(ClipmapCount) - 1;
        }
    };

    class FVirtualShadowMapClipmap
    {
    public:
        struct FLevelData
        {
            int AbsoluteLevel = 0;
            float LevelRadius = 0.0f;
            float HalfLevelDim = 0.0f;
            float TexelWorldSize = 0.0f;
            float ZHalfRange = 0.0f;
            Vector3 WorldCenter = Vector3::Zero;
            Matrix ViewToClip = Matrix::Identity;
            Matrix WorldToClip = Matrix::Identity;
        };

        FVirtualShadowMapClipmap() = default;
        FVirtualShadowMapClipmap(const DX12Camera& camera,
                                 const DX12Light& mainLight,
                                 FVirtualShadowMap& virtualShadowMap,
                                 const FVirtualShadowMapClipmapConfig& clipmapConfig);

        void Update(const DX12Camera& camera,
                    const DX12Light& mainLight,
                    FVirtualShadowMap& virtualShadowMap,
                    const FVirtualShadowMapClipmapConfig& clipmapConfig);

        void FillCascadeData(std::vector<VSMCascadeData>& outCascades) const;

        const FVirtualShadowMapClipmapConfig& GetConfig() const noexcept
        {
            return m_config;
        }

        int GetFirstLevel() const noexcept
        {
            return m_config.FirstLevel;
        }

        int GetLastLevel() const noexcept
        {
            return m_config.GetLastLevel();
        }

        UINT GetLevelCount() const noexcept
        {
            return static_cast<UINT>(m_levelData.size());
        }

        UINT GetDimPages() const noexcept
        {
            return m_config.DimPages;
        }

        const Matrix& GetWorldToLightView() const noexcept
        {
            return m_worldToLightView;
        }

        const std::vector<FLevelData>& GetLevelData() const noexcept
        {
            return m_levelData;
        }

        const FLevelData& GetLevelData(UINT index) const noexcept
        {
            return m_levelData[index];
        }

        static float GetLevelRadius(float absoluteLevel);

    private:
        FVirtualShadowMapClipmapConfig m_config;
        Matrix m_worldToLightView = Matrix::Identity;
        Matrix m_lightViewToWorld = Matrix::Identity;
        Vector3 m_lightUp = Vector3::UnitY;

        std::vector<FLevelData> m_levelData;
    };
}