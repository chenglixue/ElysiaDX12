#pragma once

#include "src/Runtime/RenderCore/public/VSM/VirtualShadowMapDefinitions.h"

namespace ElysiaRenderer
{
    class FVirtualShadowMap
    {
    public:
        static constexpr UINT ClipmapCount = 4;
        static constexpr UINT PageSize = VSM_PAGE_SIZE;
        static constexpr UINT Log2PageSize = VSM_LOG2_PAGE_SIZE;
        static constexpr UINT DimPages = VSM_DIM_PAGES;
        static constexpr UINT Log2DimPages = VSM_LOG2_DIM_PAGES;

    private:
    };
}