#pragma once

#include <bit>
#include "Programs/public/Helper.h"
#include "src/Runtime/RenderCore/public/VSM/VirtualShadowMapDefinitions.h"

namespace ElysiaRenderer
{
    struct alignas(16) VSMCascadeData
    {
        Matrix LightViewProj; // World -> Light Clip (Standard-Z: near 0.0, far 1.0)
        Vector4 WorldCenterAndRadius; // xyz = snapped world center, w = flip radius R_c (ortho half-extent = 2 * R_c)
        Vector4 PageOffsetAndBias;
        // xy = D3D12 integer page delta (newVPage - oldVPage), z = texel world width, w = zHalfRange
    };

    static_assert(sizeof(VSMCascadeData) == 96, "VSMCascadeData must match VSMCommon.hlsli layout");

    class FVirtualShadowMap
    {
    public:
        static constexpr UINT PageSize = VSM_PAGE_SIZE;
        static constexpr UINT PageSizeMask = VSM_PAGE_SIZE_MASK;
        static constexpr UINT Log2PageSize = VSM_LOG2_PAGE_SIZE;

        int FirstLevel = 2;
        UINT ClipmapCount = 4u;
        UINT DimPages = VSM_DEFAULT_DIM_PAGES;
        UINT Log2DimPages = VSM_DEFAULT_LOG2_DIM_PAGES;
        UINT PhysPoolPagesPerAxis = 16u;
        UINT MaxPhysicalPages = 256u;

        void Configure(int firstLevel,
                       UINT clipmapCount,
                       UINT dimPages,
                       UINT physPoolPagesPerAxis) noexcept
        {
            FirstLevel = firstLevel;
            ClipmapCount = clipmapCount;
            DimPages = dimPages;
            Log2DimPages = (dimPages > 0u) ? static_cast<UINT>(std::countr_zero(dimPages)) : 0u;
            PhysPoolPagesPerAxis = physPoolPagesPerAxis;
            MaxPhysicalPages = physPoolPagesPerAxis * physPoolPagesPerAxis;
        }

        int GetLastLevel() const noexcept { return FirstLevel + static_cast<int>(ClipmapCount) - 1; }
        UINT GetVirtualResolution() const noexcept { return DimPages * PageSize; }
        UINT GetPageTableWidth() const noexcept { return DimPages; }
        UINT GetPageTableHeight() const noexcept { return DimPages * ClipmapCount; }
        UINT GetPhysicalPoolResolution() const noexcept { return PhysPoolPagesPerAxis * PageSize; }
    };
}