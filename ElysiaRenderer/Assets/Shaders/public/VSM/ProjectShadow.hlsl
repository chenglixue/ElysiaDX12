#include <private/Common.hlsl>
#include <private/ShadingCommon.hlsl>
#include <private/VSMCommon.hlsli>

#define PROJECT_SHADOW_THREAD_GROUP [numthreads(PROJECT_SHADOW_GROUP_SIZE, PROJECT_SHADOW_GROUP_SIZE, 1)]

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
    uint g_PageTableSRV;
    uint g_PhysicalPoolSRV;
    uint g_ShadowMaskUAV;
};

PROJECT_SHADOW_THREAD_GROUP
void ProjectShadowCS(UINT3 GroupPos : SV_GroupID,
                     UINT3 ThreadPosInGroup : SV_GroupThreadID,
                     UINT GroupIndex : SV_GroupIndex,
                     UINT3 GlobalPos : SV_DispatchThreadID)
{
    UINT2 ReadPos = GlobalPos.xy;
    if (IsThreadOutWorkArea(ReadPos, g_ScreenSize))
        return;

    RWTexture2D<float> shadowMask = ResourceDescriptorHeap[g_ShadowMaskUAV];
    float rawDepth = LoadTexture2D(OpaqueDepthIndex, int2(ReadPos)).r;
    BRANCH
    if (rawDepth >= 1.0f)
    {
        shadowMask[ReadPos] = 1.0f;
        return;
    }

    float2 ScreenUV = (float2(ReadPos) + 0.5f) * g_ScreenSize.zw;
    float3 PositionWS = ComputeWorldSpacePosition(ScreenUV, rawDepth, g_CurrJitterViewProjInv);
    float3 NormalWS = DecodeNormal(LoadTexture2D(GBuffer3Index, int2(ReadPos)).rgb);
    NormalWS *= rsqrt(max(dot(NormalWS, NormalWS), 1e-12f));

    StructuredBuffer<VSMCascadeData> cascades = ResourceDescriptorHeap[g_CascadeBufferSRV];
    uint level;
    float3 shadowUVZ;
    uint2 vPage;
    if (!VSMResolveReceiverPage(PositionWS,
                                NormalWS,
                                cameraPosWS.xyz,
                                g_FirstLevel,
                                g_ResolutionLodBias,
                                g_NormalBiasTexels,
                                g_ClipmapCount,
                                g_DimPages,
                                cascades,
                                level,
                                shadowUVZ,
                                vPage))
    {
        shadowMask[ReadPos] = 1.0f;
        return;
    }

    Texture2D<uint> pageTable = ResourceDescriptorHeap[g_PageTableSRV];
    uint entry = pageTable[VSMGetPageTableCoord(level, vPage, g_DimPages)];

    uint2 physPage;
    bool bNeedsRender;
    bool bValid = VSMDecodePageTable(entry, physPage, bNeedsRender);
    if (!bValid)
    {
        shadowMask[ReadPos] = 1.0f;
        return;
    }

    uint virtualRes = g_DimPages * VSM_PAGE_SIZE;
    uint2 vTexel = min((uint2)floor(shadowUVZ.xy * (float)virtualRes),
                       uint2(virtualRes - 1u, virtualRes - 1u));
    uint2 pTexel = physPage * VSM_PAGE_SIZE + (vTexel % VSM_PAGE_SIZE);

    Texture2D<uint> physicalPool = ResourceDescriptorHeap[g_PhysicalPoolSRV];
    float shadowDepth = asfloat(physicalPool[pTexel]);
    shadowMask[ReadPos] = (shadowUVZ.z <= shadowDepth) ? 1.0f : 0.0f;
}