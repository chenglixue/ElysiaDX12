#include "private\ShadingCommon.hlsl"
#include "private\SSSR\SSSRCommon.hlsli"
#include "private\SSSR\SSSRDenoiserCommon.hlsli"

#define SSSR_DENOISE_THREAD_COUNT (SSSR_DENOISE_GROUP_SIZE * SSSR_DENOISE_GROUP_SIZE)
#define SSSR_DENOISE_THREAD_GROUP [numthreads(SSSR_DENOISE_GROUP_SIZE, SSSR_DENOISE_GROUP_SIZE, 1)]

cbuffer PassConstant : register(b0, perPassSpace)
{
    Matrix viewMatrix;
    Matrix viewMatrix_I;
    Matrix projMatrix;
    Matrix projMatrix_I;
    Matrix viewProjMatrix;
    Matrix viewProjMatrix_I;
    Matrix preViewProjMatrix;

    float4 g_TargetSize;
    float g_RoughnessThreshold;
    float g_TemporalStabilityFactor;
    float g_TemporalVarianceThreshold;
    UINT g_FrameIndex;
    UINT g_HasHistory;
    UINT g_MaxAccumulatedSamples;

    // SRVs
    UINT g_DenoiserTileListBufferIndex;
    UINT g_InRadianceTexIndex;
    UINT g_RoughnessTexIndex;
    UINT g_AverageRadianceTexIndex;
    UINT g_InVarianceTexIndex;
    UINT g_InSampleCountTexIndex;

    // UAVs
    UINT g_OutRadianceUAV;
    UINT g_OutVarianceUAV;
}

groupshared uint g_DNSR_Shared_0[16][16];
groupshared uint g_DNSR_Shared_1[16][16];
groupshared uint g_DNSR_Shared_2[16][16];
groupshared uint g_DNSR_Shared_3[16][16];
groupshared float g_DNSR_Shared_Depth[16][16];

struct DNSR_SSSR_NeighborhoodSample
{
    min16float3 Radiance;
    min16float Variance;
    min16float3 NormalWS;
    float LinearDepth;
};

min16float DNSR_SSSR_LoadRoughness(int2 SamplePos)
{
    return (min16float)LoadTexture2D(g_RoughnessTexIndex, SamplePos).r;
}

min16float3 DNSR_SSSR_SampleAverageRadiance(float2 SampleUV)
{
    return (min16float3)SSSR_DNSR_SanitizeRadiance(
        SampleTexture2D_LOD(g_AverageRadianceTexIndex, SampleUV, ClampLinearSampler, 0.0f).rgb);
}

void DNSR_SSSR_LoadNeighborhood(int2 SamplePos,
                                UINT2 ScreenSize,
                                out min16float3 Radiance,
                                out min16float Variance,
                                out min16float3 NormalWS,
                                out float LinearDepth)
{
    int2 ClampedPos = SSSR_DNSR_ClampPixelCoord(SamplePos, ScreenSize);
    Radiance = (min16float3)SSSR_DNSR_SanitizeRadiance(LoadTexture2D(g_InRadianceTexIndex, ClampedPos).rgb);
    Variance = (min16float)max(LoadTexture2D(g_InVarianceTexIndex, ClampedPos).r, 0.0f);
    NormalWS = (min16float3)SSSR_DNSR_LoadNormalWS(ClampedPos, GBuffer3Index);
    float RawDepth = LoadTexture2D(OpaqueDepthIndex, ClampedPos).r;
    LinearDepth = SSSR_DNSR_GetLinearDepth(RawDepth);
}

void DNSR_SSSR_StoreInGroupSharedMemory(int2 PosInGroup,
                                        min16float3 Radiance,
                                        min16float Variance,
                                        min16float3 NormalWS,
                                        float LinearDepth)
{
    g_DNSR_Shared_0[PosInGroup.y][PosInGroup.x] = SSSR_DNSR_PackFloat16((float2)Radiance.xy);
    g_DNSR_Shared_1[PosInGroup.y][PosInGroup.x] = SSSR_DNSR_PackFloat16((float2)Radiance.zz);
    g_DNSR_Shared_2[PosInGroup.y][PosInGroup.x] = SSSR_DNSR_PackFloat16((float2)NormalWS.xy);
    g_DNSR_Shared_3[PosInGroup.y][PosInGroup.x] = SSSR_DNSR_PackFloat16(float2((float)NormalWS.z, (float)Variance));
    g_DNSR_Shared_Depth[PosInGroup.y][PosInGroup.x] = LinearDepth;
}

DNSR_SSSR_NeighborhoodSample DNSR_SSSR_LoadFromGroupSharedMemory(int2 Idx)
{
    uint2 PackedRadiance = uint2(g_DNSR_Shared_0[Idx.y][Idx.x], g_DNSR_Shared_1[Idx.y][Idx.x]);
    float4 UnpackedRadiance = SSSR_DNSR_UnpackFloat16_4(PackedRadiance);
    uint2 PackedNormalVariance = uint2(g_DNSR_Shared_2[Idx.y][Idx.x], g_DNSR_Shared_3[Idx.y][Idx.x]);
    float4 UnpackedNormalVariance = SSSR_DNSR_UnpackFloat16_4(PackedNormalVariance);

    DNSR_SSSR_NeighborhoodSample SampleData;
    SampleData.Radiance = (min16float3)UnpackedRadiance.xyz;
    SampleData.NormalWS = (min16float3)UnpackedNormalVariance.xyz;
    SampleData.Variance = (min16float)UnpackedNormalVariance.w;
    SampleData.LinearDepth = g_DNSR_Shared_Depth[Idx.y][Idx.x];
    return SampleData;
}

void DNSR_SSSR_InitGroupSharedMemory(int2 GlobalPos, int2 PosInGroup, UINT2 ScreenSize)
{
    // Load 16x16 region into shared memory using 4 8x8 blocks.
    int2 Offset[4] = {int2(0, 0), int2(8, 0), int2(0, 8), int2(8, 8)};

    min16float3 Radiance[4];
    min16float Variance[4];
    min16float3 NormalWS[4];
    float LinearDepth[4];

    // Start in the upper left corner of the 16x16 region.
    GlobalPos -= 4;

    for (int i = 0; i < 4; ++i)
    {
        DNSR_SSSR_LoadNeighborhood(GlobalPos + Offset[i],
                                   ScreenSize,
                                   Radiance[i],
                                   Variance[i],
                                   NormalWS[i],
                                   LinearDepth[i]);
    }

    for (int j = 0; j < 4; ++j)
    {
        DNSR_SSSR_StoreInGroupSharedMemory(PosInGroup + Offset[j],
                                           Radiance[j],
                                           Variance[j],
                                           NormalWS[j],
                                           LinearDepth[j]);
    }
}

void DNSR_SSSR_StorePrefilteredReflections(int2 WritePos, min16float3 Radiance, min16float Variance)
{
    RWTexture2D<float4> OutRadianceTex = ResourceDescriptorHeap[g_OutRadianceUAV];
    RWTexture2D<float> OutVarianceTex = ResourceDescriptorHeap[g_OutVarianceUAV];

    float3 SafeRadiance = SSSR_DNSR_SanitizeRadiance((float3)Radiance);
    float SafeVariance = (isnan((float)Variance) || isinf((float)Variance)) ? 0.0f : max((float)Variance, 0.0f);

    OutRadianceTex[WritePos] = float4(SafeRadiance, 1.0f);
    OutVarianceTex[WritePos] = SafeVariance;
}

void DNSR_SSSR_Resolve(int2 PosInGroup,
                       min16float3 AverageRadiance,
                       DNSR_SSSR_NeighborhoodSample Center,
                       out min16float3 ResolvedRadiance,
                       out min16float ResolvedVariance)
{
    // Initial weight suppresses fireflies before accumulating neighbors.
    min16float AccumulatedWeight = (min16float)SSSR_DNSR_GetRadianceWeight(
        (float3)AverageRadiance,
        (float3)Center.Radiance,
        (float)Center.Variance);
    min16float3 AccumulatedRadiance = Center.Radiance * AccumulatedWeight;
    min16float AccumulatedVariance = Center.Variance * AccumulatedWeight * AccumulatedWeight;

    // First 15 Halton(2,3) offsets stretched to [-3, 3], excluding the center pixel.
    const uint SampleCount = 15u;
    const int2 SampleOffsets[15] = {
        int2(0, 1),  int2(-2, 1),  int2(2, -3), int2(-3, 0), int2(1, 2),
        int2(-1, -2), int2(3, 0),  int2(-3, 3), int2(0, -3), int2(-1, -1),
        int2(2, 1),  int2(-2, -2), int2(1, 0),  int2(0, 2),  int2(3, -1)
    };

    min16float VarianceWeight = (min16float)max(
        SSSR_DNSR_PREFILTER_VARIANCE_BIAS,
        1.0f - exp(-((float)Center.Variance * SSSR_DNSR_PREFILTER_VARIANCE_WEIGHT)));

    for (uint i = 0u; i < SampleCount; ++i)
    {
        int2 SampleIdx = PosInGroup + SampleOffsets[i];
        DNSR_SSSR_NeighborhoodSample Neighbor = DNSR_SSSR_LoadFromGroupSharedMemory(SampleIdx);

        float Weight = 1.0f;
        Weight *= SSSR_DNSR_GetEdgeStoppingNormalWeight((float3)Center.NormalWS, (float3)Neighbor.NormalWS);
        Weight *= SSSR_DNSR_GetEdgeStoppingDepthWeight(Center.LinearDepth, Neighbor.LinearDepth);
        Weight *= SSSR_DNSR_GetRadianceWeight((float3)AverageRadiance, (float3)Neighbor.Radiance, (float)Center.Variance);
        Weight *= (float)VarianceWeight;

        min16float WeightH = (min16float)Weight;
        AccumulatedWeight += WeightH;
        AccumulatedRadiance += WeightH * Neighbor.Radiance;
        AccumulatedVariance += WeightH * WeightH * Neighbor.Variance;
    }

    float SafeWeight = max((float)AccumulatedWeight, 1.0e-4f);
    ResolvedRadiance = (min16float3)((float3)AccumulatedRadiance / SafeWeight);
    ResolvedVariance = (min16float)((float)AccumulatedVariance / max(SafeWeight * SafeWeight, 1.0e-6f));
}

void DNSR_Prefilter(UINT2 RemapThreadPosInGroup, UINT2 RemapGlobalThreadPos)
{
    const UINT2 ScreenSize = (UINT2)g_TargetSize.xy;
    const int2 PixelPos = (int2)RemapGlobalThreadPos;
    const bool bOutOfBounds = any(RemapGlobalThreadPos >= ScreenSize);

    min16float CenterRoughness = bOutOfBounds ? (min16float)1.0 : DNSR_SSSR_LoadRoughness(PixelPos);
    DNSR_SSSR_InitGroupSharedMemory(PixelPos, (int2)RemapThreadPosInGroup, ScreenSize);
    GroupMemoryBarrierWithGroupSync();

    RemapThreadPosInGroup += 4; // Center threads in groupshared memory

    if (bOutOfBounds)
    {
        return;
    }

    DNSR_SSSR_NeighborhoodSample Center = DNSR_SSSR_LoadFromGroupSharedMemory((int2)RemapThreadPosInGroup);
    min16float3 ResolvedRadiance = Center.Radiance;
    min16float ResolvedVariance = Center.Variance;

    bool bNeedsDenoiser = (Center.Variance > (min16float)0.0) &&
                          SSSR_DNSR_NeedsDenoiser((float)CenterRoughness, g_RoughnessThreshold);
    if (bNeedsDenoiser)
    {
        float2 AvgUV = SSSR_DNSR_GetAverageRadianceUV(RemapGlobalThreadPos, ScreenSize);
        min16float3 AverageRadiance = DNSR_SSSR_SampleAverageRadiance(AvgUV);
        DNSR_SSSR_Resolve((int2)RemapThreadPosInGroup,
                          AverageRadiance,
                          Center,
                          /* out */ ResolvedRadiance,
                          /* out */ ResolvedVariance);
    }

    DNSR_SSSR_StorePrefilteredReflections(PixelPos, ResolvedRadiance, ResolvedVariance);
}

SSSR_DENOISE_THREAD_GROUP
void DoPrefilter(UINT3 GroupPos : SV_GroupID,
                 UINT3 ThreadPosInGroup : SV_GroupThreadID,
                 UINT GroupIndex : SV_GroupIndex,
                 UINT3 GlobalPos : SV_DispatchThreadID)
{
    UINT2 RemapGlobalThreadPos;
    UINT2 RemapThreadPosInGroup;
    SSSR_DNSR_GetDenoiserDispatchCoord(g_DenoiserTileListBufferIndex,
                                       GroupPos.x,
                                       GroupIndex,
                                       RemapGlobalThreadPos,
                                       RemapThreadPosInGroup);

    DNSR_Prefilter(RemapThreadPosInGroup, RemapGlobalThreadPos);
}
