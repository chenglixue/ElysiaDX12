#ifndef VSM_COMMON_HLSLI
#define VSM_COMMON_HLSLI

// Shared Virtual Shadow Map definitions (Standard-Z: near = 0.0, far = 1.0).
// All layout dimensions (clipmapCount, dimPages, physPoolPagesX, maxPhysPages) are passed
// dynamically via pass constants so Render Settings can resize VSM without recompiling shaders.

#define VSM_PAGE_SIZE         128u
#define VSM_LOG2_PAGE_SIZE    7u
#define VSM_PAGE_SIZE_MASK    127u
#define VSM_MAX_CLIPMAP_COUNT 12u

// Standard-Z (near 0.0, far 1.0): clear physical depth pages to asuint(1.0f) and write with InterlockedMin.
#define VSM_DEPTH_CLEAR_UINT  0x3F800000u

// Page table entry bit layout:
//   [0..9]   : physical page X (0..1023)
//   [10..19] : physical page Y (0..1023)
//   [30]     : dirty / needs rasterization this frame (1 = render, 0 = reuse cached page)
//   [31]     : valid mapping bit (1 = mapped to a physical slot)
#define VSM_PT_VALID_BIT      0x80000000u
#define VSM_PT_DIRTY_BIT      0x40000000u

struct VSMCascadeData
{
    row_major float4x4 LightViewProj;  // World -> Light Clip (Standard-Z: near 0.0, far 1.0)
    float4 WorldCenterAndRadius;       // xyz = page-snapped world center, w = clipmap radius
    float4 PageOffsetAndBias;          // xy = cross-frame integer page delta, z = texel world width, w = zHalfRange
};

// All clipmap levels are stacked vertically in one 2D R32_UINT texture of size [dimPages, dimPages * clipmapCount].
uint2 VSMGetPageTableCoord(uint clipmapIdx, uint2 vPage, uint dimPages)
{
    return uint2(vPage.x, clipmapIdx * dimPages + vPage.y);
}

uint VSMEncodePageTable(uint2 physPage, bool bNeedsRender)
{
    return (physPage.x & 0x3FFu)
         | ((physPage.y & 0x3FFu) << 10u)
         | VSM_PT_VALID_BIT
         | (bNeedsRender ? VSM_PT_DIRTY_BIT : 0u);
}

bool VSMDecodePageTable(uint entry, out uint2 physPage, out bool bNeedsRender)
{
    physPage     = uint2(entry & 0x3FFu, (entry >> 10u) & 0x3FFu);
    bNeedsRender = (entry & VSM_PT_DIRTY_BIT) != 0u;
    return (entry & VSM_PT_VALID_BIT) != 0u;
}

uint2 VSMPhysIndexToPage(uint idx, uint physPoolPagesX)
{
    return uint2(idx % physPoolPagesX, idx / physPoolPagesX);
}

// Select clipmap level by distance from camera plus UE-style ResolutionLodBiasDirectional.
uint VSMChooseClipmapLevel(float3 posWS,
                           float3 camPosWS,
                           float firstLevelRadius,
                           float resolutionLodBias,
                           uint clipmapCount)
{
    float dist = length(posWS - camPosWS);
    float rawLevel = log2(max(dist / max(firstLevelRadius, 1e-3f), 1.0f)) + resolutionLodBias;
    int level = (int)floor(rawLevel);
    return (uint)clamp(level, 0, (int)clipmapCount - 1);
}

#endif
