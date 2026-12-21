#include <private/Common.hlsl>
#include <private/ShadingCommon.hlsl>
#include <private/VSMCommon.hlsli>

#define VSM_VISUALIZE_THREAD_GROUP [numthreads(VSM_VISUALIZE_GROUP_SIZE, VSM_VISUALIZE_GROUP_SIZE, 1)]

cbuffer PassConstant : register(b0, perPassSpace)
{
    Matrix g_CurrJitterViewProjInv;
    float4 g_ScreenSize;
    uint g_ClipmapCount;
    uint g_DimPages;
    int g_FirstLevel;
    float g_ResolutionLodBias;
    float g_NormalBiasTexels;
    uint g_CascadeBufferSRV;
    uint g_VisualizeMode;
    uint g_PageRequestSRV;
    uint g_OutputUAV;
    uint g_MaxPhysPages;
    uint g_PageTableSRV;
    uint g_AllocCounterSRV;
    uint g_PhysPoolPagesX;
    uint g_PhysicalPoolSRV;
};

float3 VSMIntToColor(uint index)
{
    uint hash = index ^ (index >> 16u);
    hash *= 0x85ebca6bu;
    hash ^= hash >> 13u;
    hash *= 0xc2b2ae35u;
    hash ^= hash >> 16u;
    return float3(uint3(hash, hash >> 8u, hash >> 16u) & 255u) / 255.0f;
}

float3 VSMPhysicalPoolColor(uint2 ThreadPos, uint2 screen, uint activePages)
{
    const uint margin = 16u;
    uint availW = screen.x - min(screen.x, 2u * margin);
    uint availH = screen.y - min(screen.y, 2u * margin);
    uint atlasSize = max(1u, min(availW, availH));
    uint2 atlasOrigin = (screen - atlasSize) / 2u;
    if (any(ThreadPos < atlasOrigin) || any(ThreadPos >= atlasOrigin + atlasSize))
        return float3(0.03f, 0.035f, 0.045f);

    uint poolPagesX = max(g_PhysPoolPagesX, 1u);
    uint poolRes = poolPagesX * VSM_PAGE_SIZE;
    uint2 localPos = ThreadPos - atlasOrigin;
    uint2 physPage = min((localPos * poolPagesX) / atlasSize, uint2(poolPagesX - 1u, poolPagesX - 1u));
    uint physIdx = physPage.y * poolPagesX + physPage.x;

    // Mark only the first screen pixel of each page and close the outer edges.
    uint2 prevPage = ((max(localPos, 1u) - 1u) * poolPagesX) / atlasSize;
    if (any(localPos == 0u) || any(localPos == atlasSize - 1u) || any(prevPage != physPage))
        return physIdx < activePages ? float3(0.46f, 0.62f, 0.66f) : float3(0.15f, 0.16f, 0.18f);
    if (physIdx >= activePages)
        return float3(0.06f, 0.08f, 0.12f);

    // Round the footprint outwards, stopping at the current page's exclusive end.
    uint2 begin = localPos * poolRes / atlasSize;
    uint2 end = min(((localPos + 1u) * poolRes + atlasSize - 1u) / atlasSize, (physPage + 1u) * VSM_PAGE_SIZE);
    uint2 extent = end - begin;
    uint2 samples = min(extent, 4u);
    Texture2D<uint> physicalPool = ResourceDescriptorHeap[g_PhysicalPoolSRV];
    uint minRaw = 0xFFFFFFFFu;
    for (uint y = 0u; y < samples.y; ++y)
    {
        for (uint x = 0u; x < samples.x; ++x)
        {
            uint2 offset = ((2u * uint2(x, y) + 1u) * extent) / (2u * samples);
            minRaw = min(minRaw, physicalPool[begin + offset]);
        }
    }
    if (minRaw == VSM_DEPTH_CLEAR_UINT)
        return float3(0.24f, 0.34f, 0.38f);
    if (minRaw < VSM_DEPTH_CLEAR_UINT)
    {
        float d = saturate(asfloat(minRaw));
        return float3(d, d, d);
    }
    return float3(1.0f, 0.45f, 0.05f);
}

VSM_VISUALIZE_THREAD_GROUP
void VSMVisualizeCS(uint3 dispatchID : SV_DispatchThreadID)
{
    uint2 ThreadPos = dispatchID.xy;
    if (IsThreadOutWorkArea(ThreadPos, g_ScreenSize))
        return;

    Texture2D<uint> pageRequest = ResourceDescriptorHeap[g_PageRequestSRV];
    Texture2D<uint> pageTable = ResourceDescriptorHeap[g_PageTableSRV];
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_OutputUAV];
    const float3 hitColor = float3(0.12f, 1.0f, 0.18f);
    const float3 missColor = g_VisualizeMode == 3u ? float3(0.32f, 0.02f, 0.01f) : float3(1.0f, 0.06f, 0.04f);
    const float3 overflowColor = float3(1.0f, 0.0f, 0.85f);
    if (g_VisualizeMode == 3u || g_VisualizeMode == 4u)
    {
        StructuredBuffer<uint> allocCounter = ResourceDescriptorHeap[g_AllocCounterSRV];
        uint allocCount = allocCounter[0];
        bool bOverflow = allocCount > g_MaxPhysPages;
        float usage = saturate((float)allocCount / (float)max(g_MaxPhysPages, 1u));
        uint2 screen = (uint2)g_ScreenSize.xy;
        const float3 alertColor = float3(1.0f, 0.05f, 0.45f);
        if (bOverflow && any(min(ThreadPos, screen - 1u - ThreadPos) < 4u))
        {
            output[ThreadPos] = float4(alertColor, 1.0f);
            return;
        }

        const uint margin = 8u;
        const uint barHeight = 14u;
        uint right = screen.x - min(margin, screen.x);
        uint barWidth = min(right, clamp(screen.x / 4u, 64u, 220u));
        uint2 barPos = ThreadPos - uint2(right - barWidth, margin);
        if (barPos.x < barWidth && barPos.y < barHeight)
        {
            bool border = any(barPos == 0u) || barPos.x == barWidth - 1u || barPos.y == barHeight - 1u;
            bool tick = barPos.x == barWidth / 4u || barPos.x == barWidth / 2u || barPos.x == barWidth * 3u / 4u;
            float3 fill = (bOverflow || usage >= 0.95f) ? alertColor
                        : (usage >= 0.7f ? float3(1.0f, 0.72f, 0.05f) : hitColor);
            float3 color = (float)barPos.x - 0.5f < usage * ((float)barWidth - 2.0f) ? fill : 0.08f;
            if (border || tick)
                color = 0.85f;
            output[ThreadPos] = float4(color, 1.0f);
            return;
        }

        if (g_VisualizeMode == 4u)
        {
            uint activePages = min(allocCount, g_MaxPhysPages);
            output[ThreadPos] = float4(VSMPhysicalPoolColor(ThreadPos, screen, activePages), 1.0f);
            return;
        }

        const uint tileTop = margin + barHeight + margin;
        uint tileSize = min(g_DimPages, min(right, max(1u, screen.y / (2u * g_ClipmapCount))));
        if (ThreadPos.y >= tileTop && ThreadPos.x >= right - tileSize && ThreadPos.x < right)
        {
            uint level = (ThreadPos.y - tileTop) / (tileSize + 1u);
            if (level < g_ClipmapCount)
            {
                uint2 pixel = uint2(ThreadPos.x - (right - tileSize), (ThreadPos.y - tileTop) % (tileSize + 1u));
                float3 color = 0.45f;
                if (pixel.y < tileSize)
                {
                    uint2 begin = pixel * g_DimPages / tileSize;
                    uint2 end = (pixel + 1u) * g_DimPages / tileSize;
                    bool hasValid = false;
                    bool hasOverflow = false;
                    for (uint row = begin.y; row < end.y; ++row)
                    {
                        for (uint col = begin.x; col < end.x; ++col)
                        {
                            uint2 coord = VSMGetPageTableCoord(level, uint2(col, row), g_DimPages);
                            bool bValid = (pageTable[coord] & VSM_PT_VALID_BIT) != 0u;
                            uint req = pageRequest[coord];
                            hasValid = hasValid || bValid;
                            hasOverflow = hasOverflow || (req != 0u && !bValid);
                        }
                    }
                    color = hasOverflow ? overflowColor : (hasValid ? hitColor : 0.08f);
                }
                output[ThreadPos] = float4(color, 1.0f);
                return;
            }
        }
    }

    if (g_VisualizeMode == 2u)
    {
        uint tileSize = min(g_DimPages, min((uint)g_ScreenSize.x,
                            max(1u, (uint)g_ScreenSize.y / (2u * g_ClipmapCount))));
        uint left = (uint)g_ScreenSize.x - tileSize;
        uint level = ThreadPos.y / (tileSize + 1u);
        if (ThreadPos.x >= left && level < g_ClipmapCount)
        {
            uint2 pixel = uint2(ThreadPos.x - left, ThreadPos.y % (tileSize + 1u));
            float3 color = 0.45f;
            if (pixel.y < tileSize)
            {
                uint2 begin = pixel * g_DimPages / tileSize;
                uint2 end = (pixel + 1u) * g_DimPages / tileSize;
                uint requested = 0u;
                for (uint row = begin.y; row < end.y; ++row)
                    for (uint col = begin.x; col < end.x; ++col)
                        requested |= pageRequest[VSMGetPageTableCoord(level, uint2(col, row), g_DimPages)];
                color = requested ? hitColor : float3(0.08f, 0.08f, 0.08f);
            }
            output[ThreadPos] = float4(color, 1.0f);
            return;
        }
    }

    float rawDepth = LoadTexture2D(OpaqueDepthIndex, int2(ThreadPos)).r;
    if (rawDepth >= 1.0f)
    {
        output[ThreadPos] = float4(0.035f, 0.045f, 0.06f, 1.0f);
        return;
    }

    float2 screenUV = (float2(ThreadPos) + 0.5f) * g_ScreenSize.zw;
    float3 posWS = ComputeWorldSpacePosition(screenUV, rawDepth, g_CurrJitterViewProjInv);
    float3 normalWS = DecodeNormal(LoadTexture2D(GBuffer3Index, int2(ThreadPos)).rgb);
    normalWS *= rsqrt(max(dot(normalWS, normalWS), 1e-12f));

    StructuredBuffer<VSMCascadeData> cascades = ResourceDescriptorHeap[g_CascadeBufferSRV];
    uint level;
    float3 shadowUVZ;
    uint2 vPage;
    float3 color = g_VisualizeMode == 2u ? missColor : float3(0.1f, 0.1f, 0.1f);
    if (VSMResolveReceiverPage(posWS, normalWS, cameraPosWS.xyz, g_FirstLevel, g_ResolutionLodBias,
                               g_NormalBiasTexels, g_ClipmapCount, g_DimPages, cascades, level, shadowUVZ, vPage))
    {
        float3 levelColor = VSMIntToColor(level);
        float ndotl = saturate(dot(normalWS, -mainLight.m_lightDir.xyz));
        if (g_VisualizeMode == 0u)
            color = 0.8f * levelColor + 0.2f * ndotl;
        else if (g_VisualizeMode == 3u)
        {
            uint2 coord = VSMGetPageTableCoord(level, vPage, g_DimPages);
            uint2 physPage;
            bool bNeedsRender;
            bool bValid = VSMDecodePageTable(pageTable[coord], physPage, bNeedsRender);
            uint req = pageRequest[coord];
            if (bValid)
            {
                float2 localUV = frac(shadowUVZ.xy * g_DimPages);
                float2 edge = min(localUV, 1.0f - localUV);
                color = 0.9f * VSMIntToColor(physPage.x + (physPage.y << 10u)) + 0.1f * ndotl;
                color *= lerp(0.4f, 1.0f, saturate(min(edge.x, edge.y) * VSM_PAGE_SIZE));
            }
            else if (req != 0u)
            {
                uint stripe = ((ThreadPos.x + ThreadPos.y) >> 3u) & 1u;
                color = stripe ? overflowColor : float3(0.08f, 0.0f, 0.10f);
            }
            else
                color = missColor;
        }
        else
        {
            float3 pageColor = VSMIntToColor(vPage.x + (vPage.y << 10u));
            if (g_VisualizeMode == 1u)
            {
                float2 localUV = frac(shadowUVZ.xy * g_DimPages);
                float2 edge = min(localUV, 1.0f - localUV);
                color = 0.45f * pageColor + 0.45f * levelColor + 0.1f * ndotl;
                color *= lerp(0.4f, 1.0f, saturate(min(edge.x, edge.y) * VSM_PAGE_SIZE));
            }
            else
                color = pageRequest[VSMGetPageTableCoord(level, vPage, g_DimPages)]
                      ? lerp(hitColor, pageColor, 0.15f) : missColor;
        }
    }
    output[ThreadPos] = float4(color, 1.0f);
}
