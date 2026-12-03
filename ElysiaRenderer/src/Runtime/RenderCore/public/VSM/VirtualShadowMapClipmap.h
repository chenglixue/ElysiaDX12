#pragma once

namespace ElysiaRenderer
{
    class FVirtualShadowMap;
    class DX12Light;
    class DX12Camera;

    struct FVirtualShadowMapClipmapConfig
    {
        static FVirtualShadowMapClipmapConfig GetGlobal();

        int FirstLevel = 2;
        UINT ClipmapCount = 4u;
    };

    class FVirtualShadowMapClipmap
    {
    public:
        FVirtualShadowMapClipmap(const DX12Camera& camera,
                                 const DX12Light& mainLight,
                                 FVirtualShadowMap& virtualShadowMap,
                                 const FVirtualShadowMapClipmapConfig& ClipmapConfig);

    private:
        FVirtualShadowMapClipmapConfig m_config;

        static float GetLevelRadius(float AbsoluteLevel);

    };
}