#include <private/Common.hlsl>
#include <private/ShadingCommon.hlsl>
#include <private/VSMCommon.hlsli>

#define MARK_PAGE_THREAD_GROUP [numthreads(MARK_PAGE_GROUP_SIZE, MARK_PAGE_GROUP_SIZE, 1)]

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
    uint g_PageRequestUAV;
};

bool IsSky(float RawDepth)
{
    BRANCH
    if (RawDepth >= 1.0f)
        return true;

    return false;
}

MARK_PAGE_THREAD_GROUP
void MarkPageCS(UINT3 GroupPos : SV_GroupID,
                UINT3 ThreadPosInGroup : SV_GroupThreadID,
                UINT GroupIndex : SV_GroupIndex,
                UINT3 GlobalPos : SV_DispatchThreadID)
{
    UINT2 ReadPos = GlobalPos.xy;

    BRANCH
    if (IsThreadOutWorkArea(ReadPos, g_ScreenSize))
    {
        return;
    }

    float RawDepth = LoadTexture2D(OpaqueDepthIndex, int2(ReadPos)).r;
    BRANCH
    if (IsSky(RawDepth))
    {
        return;
    }

    float2 ScreenUV = (float2(ReadPos) + 0.5f) * g_ScreenSize.zw;
    float3 PositionWS = ComputeWorldSpacePosition(ScreenUV, RawDepth, g_CurrJitterViewProjInv);
    float3 NormalWS = DecodeNormal(LoadTexture2D(GBuffer3Index, int2(ReadPos)).rgb);
    NormalWS = normalize(NormalWS);

    StructuredBuffer<VSMCascadeData> cascades = ResourceDescriptorHeap[g_CascadeBufferSRV];
    uint level;
    float3 shadowUVZ;
    uint2 vPage;
    BRANCH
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
        return;
    }

    RWTexture2D<uint> pageRequest = ResourceDescriptorHeap[g_PageRequestUAV];
    uint2 Page = VSMGetPageTableCoord(level, vPage, g_DimPages);
    InterlockedOr(pageRequest[Page], 1u);
}