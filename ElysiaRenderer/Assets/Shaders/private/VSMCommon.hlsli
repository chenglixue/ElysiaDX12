#ifndef VSM_COMMON_HLSLI
#define VSM_COMMON_HLSLI

// Shared Virtual Shadow Map definitions (Standard-Z: near = 0.0, far = 1.0).
// All layout dimensions (clipmapCount, dimPages, physPoolPagesX, maxPhysPages) are passed
// dynamically via pass constants so Render Settings can resize VSM without recompiling shaders.

#define VSM_PAGE_SIZE         128u
#define VSM_LOG2_PAGE_SIZE    7u
#define VSM_PAGE_SIZE_MASK    127u
#define VSM_MAX_CLIPMAP_COUNT 16u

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
    float4 WorldCenterAndRadius;       // xyz = snapped world center, w = flip radius R_c (ortho half-extent = 2 * R_c)
    float4 PageOffsetAndBias;          // xy = D3D12 integer page delta (newVPage - oldVPage), z = texel world width, w = zHalfRange
};

// All clipmap levels are stacked vertically in one 2D R32_UINT texture of size [dimPages, dimPages * clipmapCount].
uint2 VSMGetPageTableCoord(uint clipmapIdx, uint2 vPage, uint dimPages)
{
    return uint2(vPage.x, clipmapIdx * dimPages + vPage.y);
}

// 打包：把 (physPage.x, physPage.y, 要不要重画, 有效=1) 拼成 1 个 uint 存进页表
uint VSMEncodePageTable(uint2 physPage, bool bNeedsRender)
{
    return (physPage.x & 0x3FFu)
         | ((physPage.y & 0x3FFu) << 10u)
         | VSM_PT_VALID_BIT
         | (bNeedsRender ? VSM_PT_DIRTY_BIT : 0u);
}

// 拆包：从页表项 entry 里拆回坐标和标志（返回值 = 是否已分配到物理槽）
bool VSMDecodePageTable(uint entry, out uint2 physPage, out bool bNeedsRender)
{
    // & 0x3FFu 只留低 10 位（0..1023）；>> 10u 把第 10..19 位的 Y 移回低位
    physPage     = uint2(entry & 0x3FFu, (entry >> 10u) & 0x3FFu);
    bNeedsRender = (entry & VSM_PT_DIRTY_BIT) != 0u; // 第 30 位：本帧要不要画深度
    return (entry & VSM_PT_VALID_BIT) != 0u;         // 第 31 位：这一页有没有效
}

uint2 VSMPhysIndexToPage(uint idx, uint physPoolPagesX)
{
    return uint2(idx % physPoolPagesX, idx / physPoolPagesX);
}

uint VSMChooseClipmapLevel(float3 posWS,
                           float3 camPosWS,
                           int firstLevel,
                           float resolutionLodBias,
                           uint clipmapCount)
{
    float dist = length(posWS - camPosWS);
    float rawLevel = log2(max(dist, 1e-4f)) + resolutionLodBias;
    int absLevel = (int)floor(rawLevel);
    return (uint)clamp(absLevel - firstLevel, 0, (int)clipmapCount - 1);
}

// Project posWS into the selected clipmap level; if aggressive negative resolutionLodBias
// pushes shadowUV outside [0, 1), step up to the enclosing coarser level.
bool VSMSelectClipmapLevelAndUV(float3 posWS,
                                float3 camPosWS,
                                int firstLevel,
                                float resolutionLodBias,
                                uint clipmapCount,
                                StructuredBuffer<VSMCascadeData> cascades,
                                out uint outLevel,
                                out float3 outShadowUVZ)
{
    uint level = VSMChooseClipmapLevel(posWS, camPosWS, firstLevel, resolutionLodBias, clipmapCount);
    for (; level < clipmapCount; ++level)
    {
        float4 clipPos = mul(float4(posWS, 1.0f), cascades[level].LightViewProj);
        float2 shadowUV = float2(clipPos.x * 0.5f + 0.5f, 0.5f - clipPos.y * 0.5f);
        if (all(shadowUV >= 0.0f) && all(shadowUV < 1.0f))
        {
            outLevel = level;
            outShadowUVZ = float3(shadowUV, clipPos.z);
            return true;
        }
    }
    outLevel = clipmapCount - 1u;
    outShadowUVZ = float3(0.0f, 0.0f, 1.0f);
    return false;
}

bool VSMResolveReceiverPage(float3 posWS,
                            float3 normalWS,
                            float3 camPosWS,
                            int firstLevel,
                            float resolutionLodBias,
                            float normalBiasTexels,
                            uint clipmapCount,
                            uint dimPages,
                            StructuredBuffer<VSMCascadeData> cascades,
                            out uint outLevel,
                            out float3 outShadowUVZ,
                            out uint2 outVPage)
{
    uint level = VSMChooseClipmapLevel(posWS, camPosWS, firstLevel,
                                       resolutionLodBias, clipmapCount);
    for (; level < clipmapCount; ++level)
    {
        float texelWorldSize = cascades[level].PageOffsetAndBias.z;
        float3 biasedPosWS = posWS + normalWS * (normalBiasTexels * texelWorldSize);
        float4 clipPos = mul(float4(biasedPosWS, 1.0f), cascades[level].LightViewProj);
        float2 shadowUV = float2(clipPos.x * 0.5f + 0.5f, 0.5f - clipPos.y * 0.5f);

        if (all(shadowUV >= 0.0f) && all(shadowUV < 1.0f) &&
            clipPos.z >= 0.0f && clipPos.z <= 1.0f)
        {
            outLevel = level;
            outShadowUVZ = float3(shadowUV, clipPos.z);
            outVPage = min((uint2)floor(shadowUV * (float)dimPages),
                           uint2(dimPages - 1u, dimPages - 1u));
            return true;
        }
    }

    outLevel = 0u;
    outShadowUVZ = float3(0.0f, 0.0f, 1.0f);
    outVPage = uint2(0u, 0u);
    return false;
}
#endif
