#include "private\ShadingCommon.hlsl"

#define GROUP_SIZE 8

cbuffer PassConstant : register(b0, perPassSpace)
{
    float4 g_TargetSize;
    float4 g_SourceSize;
    UINT g_GBufferHIZSourceTexIndex;
    UINT g_GBufferHIZTargetTexIndex;
}

void SaveHIZ(UINT2 writePos, float depth)
{
    RWTexture2D<float> HIZTex = ResourceDescriptorHeap[g_GBufferHIZTargetTexIndex];
    HIZTex[writePos] = depth;
}

// Downsample full-res Standard-Z depth (near=0, far=1) into power-of-two Hi-Z mip 0.
// Conservatively takes the maximum depth over every source pixel covered by the texel footprint.
[numthreads(GROUP_SIZE, GROUP_SIZE, 1)]
void GBuffer_Copy_Depth(uint3 GlobalID : SV_DispatchThreadID)
{
    UINT2 writePos = GlobalID.xy;
    if (writePos.x >= (uint)g_TargetSize.x || writePos.y >= (uint)g_TargetSize.y)
        return;

    float2 scale = g_SourceSize.xy * g_TargetSize.zw;
    int2 maxSrc = max(int2(g_SourceSize.xy) - int2(1, 1), int2(0, 0));
    int2 srcMin = clamp(int2(floor(float2(writePos) * scale)), int2(0, 0), maxSrc);
    int2 srcMax = clamp(int2(ceil(float2(writePos + 1u) * scale)) - int2(1, 1), srcMin, maxSrc);

    float maxDepth = 0.0f;
    for (int sy = srcMin.y; sy <= srcMax.y; ++sy)
    {
        for (int sx = srcMin.x; sx <= srcMax.x; ++sx)
        {
            float d = LoadTexture2D(OpaqueDepthIndex, int2(sx, sy)).r;
            maxDepth = max(maxDepth, d);
        }
    }

    SaveHIZ(writePos, maxDepth);
}

// Build mip i from mip i-1 via 2x2 max reduction (Standard-Z farthest occluder depth).
// Both source and target mips are bound as UAVs while m_pHIZTex is in UNORDERED_ACCESS state.
[numthreads(GROUP_SIZE, GROUP_SIZE, 1)]
void GBuffer_HIZ(uint3 GlobalID : SV_DispatchThreadID)
{
    UINT2 writePos = GlobalID.xy;
    if (writePos.x >= (uint)g_TargetSize.x || writePos.y >= (uint)g_TargetSize.y)
        return;

    RWTexture2D<float> SrcHIZTex = ResourceDescriptorHeap[g_GBufferHIZSourceTexIndex];
    UINT2 readPos = writePos * 2u;
    UINT2 maxPos = max((uint2)g_SourceSize.xy - 1u, uint2(0u, 0u));

    float d00 = SrcHIZTex[min(readPos + UINT2(0u, 0u), maxPos)];
    float d10 = SrcHIZTex[min(readPos + UINT2(1u, 0u), maxPos)];
    float d01 = SrcHIZTex[min(readPos + UINT2(0u, 1u), maxPos)];
    float d11 = SrcHIZTex[min(readPos + UINT2(1u, 1u), maxPos)];

    float maxDepth = max(max(d00, d10), max(d01, d11));
    SaveHIZ(writePos, maxDepth);
}
