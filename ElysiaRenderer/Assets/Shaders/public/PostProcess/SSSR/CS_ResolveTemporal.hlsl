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
    UINT g_ReprojectedRadianceTexIndex;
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

struct DNSR_SSSR_Moments
{
    min16float3 Mean;
    min16float3 Variance;
};

min16float3 DNSR_SSSR_LoadRadiance(int2 SamplePos, UINT2 ScreenSize)
{
    int2 ClampedPos = SSSR_DNSR_ClampPixelCoord(SamplePos, ScreenSize);
    return (min16float3)SSSR_DNSR_SanitizeRadiance(LoadTexture2D(g_InRadianceTexIndex, ClampedPos).rgb);
}

min16float3 DNSR_SSSR_LoadRadianceReprojected(int2 SamplePos)
{
    return (min16float3)SSSR_DNSR_SanitizeRadiance(LoadTexture2D(g_ReprojectedRadianceTexIndex, SamplePos).rgb);
}

min16float DNSR_SSSR_LoadRoughness(int2 SamplePos)
{
    return (min16float)LoadTexture2D(g_RoughnessTexIndex, SamplePos).r;
}

min16float DNSR_SSSR_LoadVariance(int2 SamplePos)
{
    return (min16float)max(LoadTexture2D(g_InVarianceTexIndex, SamplePos).r, 0.0f);
}

min16float DNSR_SSSR_LoadNumSamples(int2 SamplePos)
{
    return (min16float)max(LoadTexture2D(g_InSampleCountTexIndex, SamplePos).r, 0.0f);
}

min16float3 DNSR_SSSR_SampleAverageRadiance(float2 SampleUV)
{
    return (min16float3)SSSR_DNSR_SanitizeRadiance(
        SampleTexture2D_LOD(g_AverageRadianceTexIndex, SampleUV, ClampLinearSampler, 0.0f).rgb);
}

void DNSR_SSSR_StoreInGroupSharedMemory(int2 PosInGroup, min16float3 Radiance)
{
    g_DNSR_Shared_0[PosInGroup.y][PosInGroup.x] = SSSR_DNSR_PackFloat16((float2)Radiance.xy);
    g_DNSR_Shared_1[PosInGroup.y][PosInGroup.x] = SSSR_DNSR_PackFloat16((float2)Radiance.zz);
}

min16float3 DNSR_SSSR_LoadFromGroupSharedMemory(int2 Idx)
{
    uint2 PackedRadiance = uint2(g_DNSR_Shared_0[Idx.y][Idx.x], g_DNSR_Shared_1[Idx.y][Idx.x]);
    return (min16float3)SSSR_DNSR_UnpackFloat16_4(PackedRadiance).xyz;
}

void DNSR_SSSR_InitGroupSharedMemory(int2 GlobalPos, int2 PosInGroup, UINT2 ScreenSize)
{
    // Load 16x16 region into shared memory using 4 8x8 blocks.
    int2 Offset[4] = {int2(0, 0), int2(8, 0), int2(0, 8), int2(8, 8)};

    min16float3 Radiance[4];

    // Start in the upper left corner of the 16x16 region.
    GlobalPos -= 4;

    for (int i = 0; i < 4; ++i)
    {
        Radiance[i] = DNSR_SSSR_LoadRadiance(GlobalPos + Offset[i], ScreenSize);
    }

    for (int j = 0; j < 4; ++j)
    {
        DNSR_SSSR_StoreInGroupSharedMemory(PosInGroup + Offset[j], Radiance[j]);
    }
}

DNSR_SSSR_Moments DNSR_SSSR_EstimateLocalNeighborhoodInGroup(int2 RemapThreadPosInGroup)
{
    DNSR_SSSR_Moments Estimate = (DNSR_SSSR_Moments)0;

    min16float AccumulatedWeight = (min16float)0.0;
    for (int j = -SSSR_DNSR_LOCAL_NEIGHBORHOOD_RADIUS; j <= SSSR_DNSR_LOCAL_NEIGHBORHOOD_RADIUS; ++j)
    {
        for (int i = -SSSR_DNSR_LOCAL_NEIGHBORHOOD_RADIUS; i <= SSSR_DNSR_LOCAL_NEIGHBORHOOD_RADIUS; ++i)
        {
            int2 SampleIdx = RemapThreadPosInGroup + int2(i, j);
            min16float3 Radiance = DNSR_SSSR_LoadFromGroupSharedMemory(SampleIdx);
            min16float Weight = (min16float)(SSSR_DNSR_LocalNeighborhoodKernelWeight((float)i) *
                                             SSSR_DNSR_LocalNeighborhoodKernelWeight((float)j));
            AccumulatedWeight += Weight;
            Estimate.Mean += Radiance * Weight;
            Estimate.Variance += Radiance * Radiance * Weight;
        }
    }

    Estimate.Mean /= AccumulatedWeight;
    Estimate.Variance /= AccumulatedWeight;
    Estimate.Variance = abs(Estimate.Variance - Estimate.Mean * Estimate.Mean);
    return Estimate;
}

void DNSR_SSSR_StoreTemporalAccumulation(int2 WritePos, min16float3 Radiance, min16float Variance)
{
    RWTexture2D<float4> OutRadianceTex = ResourceDescriptorHeap[g_OutRadianceUAV];
    RWTexture2D<float> OutVarianceTex = ResourceDescriptorHeap[g_OutVarianceUAV];

    float3 SafeRadiance = SSSR_DNSR_SanitizeRadiance((float3)Radiance);
    float SafeVariance = (isnan((float)Variance) || isinf((float)Variance)) ? 0.0f : max((float)Variance, 0.0f);

    OutRadianceTex[WritePos] = float4(SafeRadiance, 1.0f);
    OutVarianceTex[WritePos] = SafeVariance;
}

void DNSR_ResolveTemporal(UINT2 RemapThreadPosInGroup, UINT2 RemapGlobalThreadPos)
{
    const UINT2 ScreenSize = (UINT2)g_TargetSize.xy;
    const int2 PixelPos = (int2)RemapGlobalThreadPos;
    const bool bOutOfBounds = any(RemapGlobalThreadPos >= ScreenSize);

    DNSR_SSSR_InitGroupSharedMemory(PixelPos, (int2)RemapThreadPosInGroup, ScreenSize);
    GroupMemoryBarrierWithGroupSync();

    RemapThreadPosInGroup += 4; // Center threads in groupshared memory

    if (bOutOfBounds)
    {
        return;
    }

    min16float3 NewSignal = DNSR_SSSR_LoadFromGroupSharedMemory((int2)RemapThreadPosInGroup);
    min16float Roughness = DNSR_SSSR_LoadRoughness(PixelPos);
    min16float NewVariance = DNSR_SSSR_LoadVariance(PixelPos);

    if (SSSR_DNSR_NeedsDenoiser((float)Roughness, g_RoughnessThreshold))
    {
        min16float NumSamples = DNSR_SSSR_LoadNumSamples(PixelPos);
        float2 AvgUV = SSSR_DNSR_GetAverageRadianceUV(RemapGlobalThreadPos, ScreenSize);
        min16float3 AverageRadiance = DNSR_SSSR_SampleAverageRadiance(AvgUV);

        min16float3 OldSignal = DNSR_SSSR_LoadRadianceReprojected(PixelPos);
        DNSR_SSSR_Moments LocalNeighborhood = DNSR_SSSR_EstimateLocalNeighborhoodInGroup((int2)RemapThreadPosInGroup);

        // Clip history based on current local neighborhood statistics and tile average.
        float3 MeanF = (float3)LocalNeighborhood.Mean;
        float3 VarF = max((float3)LocalNeighborhood.Variance, 0.0f);
        float3 AvgF = (float3)AverageRadiance;
        float3 ColorStd = (sqrt(VarF) + length(MeanF - AvgF)) * g_TemporalStabilityFactor * 1.4f;
        MeanF = lerp(MeanF, AvgF, 0.2f);

        float3 ClippedOldSignal = SSSR_DNSR_ClipAABB(MeanF - ColorStd, MeanF + ColorStd, (float3)OldSignal);

        float SafeNumSamples = max((float)NumSamples, 1.0f);
        float AccumulationSpeed = 1.0f / SafeNumSamples;
        float HistoryWeight = 1.0f - AccumulationSpeed;

        // Blend with tile average when sample count is low to suppress early disocclusion noise.
        float3 NewSignalF = lerp((float3)NewSignal, AvgF, 1.0f / max((float)NumSamples + 1.0f, 1.0f));

        // Clip firefly outliers around the tile average.
        NewSignalF = SSSR_DNSR_ClipAABB(AvgF - ColorStd, AvgF + ColorStd, NewSignalF);

        // Blend spatially filtered current frame with clipped temporal history.
        NewSignalF = lerp(NewSignalF, ClippedOldSignal, HistoryWeight);
        float TemporalVar = SSSR_DNSR_ComputeTemporalVariance(NewSignalF, ClippedOldSignal);
        float NewVarianceF = lerp(TemporalVar, (float)NewVariance, HistoryWeight);

        if (any(isinf(NewSignalF)) || any(isnan(NewSignalF))                              || isinf(NewVarianceF) || isnan(NewVarianceF))
        {
            NewSignalF = 0.0f;
            NewVarianceF = 0.0f;
        }

        NewSignal = (min16float3)NewSignalF;
        NewVariance = (min16float)NewVarianceF;
    }
    else if (SSSR_IsMirrorReflection((float)Roughness))
    {
        // Keep sharp mirror reflections untouched and zero variance.
        NewVariance = (min16float)0.0;
    }

    DNSR_SSSR_StoreTemporalAccumulation(PixelPos, NewSignal, NewVariance);
}

SSSR_DENOISE_THREAD_GROUP
void DoResolveTemporal(UINT3 GroupPos : SV_GroupID,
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

    DNSR_ResolveTemporal(RemapThreadPosInGroup, RemapGlobalThreadPos);
}
