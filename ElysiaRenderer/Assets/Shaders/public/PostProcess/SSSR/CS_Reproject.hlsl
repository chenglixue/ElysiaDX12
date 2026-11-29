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
    UINT g_RadianceHistoryTexIndex;
    UINT g_RoughnessTexIndex;
    UINT g_RoughnessHistoryTexIndex;
    UINT g_DepthHistoryTexIndex;
    UINT g_NormalHistoryTexIndex;
    UINT g_AverageRadianceHistoryTexIndex;
    UINT g_VarianceHistoryTexIndex;
    UINT g_SampleCountHistoryTexIndex;
    UINT g_SobolNoiseTexIndex;

    // UAVs
    UINT g_OutReprojectedRadianceUAV;
    UINT g_OutAverageRadianceUAV;
    UINT g_OutVarianceUAV;
    UINT g_OutSampleCountUAV;
}

groupshared uint g_DNSR_Shared_0[16][16];
groupshared uint g_DNSR_Shared_1[16][16];

struct DNSR_SSSR_Moments
{
    min16float3 Mean;
    min16float3 Variance;
};

min16float3 DNSR_SSSR_LoadRadiance(int2 SamplePos)
{
    int2 ClampedPos = SSSR_DNSR_ClampPixelCoord(SamplePos, (UINT2)g_TargetSize.xy);
    return (min16float3)LoadTexture2D(g_InRadianceTexIndex, ClampedPos).rgb;
}

min16float DNSR_SSSR_LoadRoughness(int2 SamplePos)
{
    return (min16float)LoadTexture2D(g_RoughnessTexIndex, SamplePos).r;
}

min16float DNSR_SSSR_LoadRayLength(int2 SamplePos)
{
    return (min16float)LoadTexture2D(g_InRadianceTexIndex, SamplePos).w;
}

float DNSR_SSSR_LoadDepth(int2 SamplePos)
{
    return LoadTexture2D(OpaqueDepthIndex, SamplePos).r;
}

min16float3 DNSR_SSSR_SampleRadianceHistory(float2 SampleUV)
{
    return (min16float3)SampleTexture2D_LOD(g_RadianceHistoryTexIndex, SampleUV, ClampLinearSampler, 0.0f).rgb;
}

min16float DNSR_SSSR_SampleRoughnessHistory(float2 SampleUV)
{
    return (min16float)SampleTexture2D_LOD(g_RoughnessHistoryTexIndex, SampleUV, ClampLinearSampler, 0.0f).r;
}

float DNSR_SSSR_SampleDepthHistory(float2 SampleUV)
{
    return SampleTexture2D_LOD(g_DepthHistoryTexIndex, SampleUV, ClampLinearSampler, 0.0f).r;
}

min16float3 DNSR_SSSR_LoadRadianceHistory(int2 SamplePos)
{
    int2 ClampedPos = SSSR_DNSR_ClampPixelCoord(SamplePos, (UINT2)g_TargetSize.xy);
    return (min16float3)LoadTexture2D(g_RadianceHistoryTexIndex, ClampedPos).rgb;
}

float DNSR_SSSR_LoadDepthHistory(int2 SamplePos)
{
    int2 ClampedPos = SSSR_DNSR_ClampPixelCoord(SamplePos, (UINT2)g_TargetSize.xy);
    return LoadTexture2D(g_DepthHistoryTexIndex, ClampedPos).r;
}

min16float3 DNSR_SSSR_LoadNormalWSHistory(int2 SamplePos)
{
    int2 ClampedPos = SSSR_DNSR_ClampPixelCoord(SamplePos, (UINT2)g_TargetSize.xy);
    return (min16float3)SSSR_DNSR_LoadNormalWS(ClampedPos, g_NormalHistoryTexIndex);
}

min16float DNSR_SSSR_SampleVarianceHistory(float2 SampleUV)
{
    return (min16float)SampleTexture2D_LOD(g_VarianceHistoryTexIndex, SampleUV, ClampLinearSampler, 0.0f).r;
}

min16float DNSR_SSSR_SampleNumSamplesHistory(float2 SampleUV)
{
    return (min16float)SampleTexture2D_LOD(g_SampleCountHistoryTexIndex, SampleUV, ClampLinearSampler, 0.0f).r;
}

void DNSR_SSSR_StoreRadianceReprojected(int2 WritePos, min16float3 Value)
{
    RWTexture2D<float4> OutReprojectedRadianceTex = ResourceDescriptorHeap[g_OutReprojectedRadianceUAV];
    OutReprojectedRadianceTex[WritePos] = float4((float3)Value, 1.0f);
}

void DNSR_SSSR_StoreAverageRadiance(int2 TilePos, float3 Value)
{
    RWTexture2D<float4> OutAverageRadianceTex = ResourceDescriptorHeap[g_OutAverageRadianceUAV];
    OutAverageRadianceTex[TilePos] = float4(Value, 1.0f);
}

void DNSR_SSSR_StoreVariance(int2 WritePos, min16float Value)
{
    RWTexture2D<float> OutVarianceTex = ResourceDescriptorHeap[g_OutVarianceUAV];
    OutVarianceTex[WritePos] = (float)Value;
}

void DNSR_SSSR_StoreNumSamples(int2 WritePos, min16float Value)
{
    RWTexture2D<float> OutSampleCountTex = ResourceDescriptorHeap[g_OutSampleCountUAV];
    OutSampleCountTex[WritePos] = (float)Value;
}

void DNSR_SSSR_StoreInGroupSharedMemory(int2 PosInGroup, min16float3 Radiance)
{
    g_DNSR_Shared_0[PosInGroup.y][PosInGroup.x] = SSSR_DNSR_PackFloat16((float2)Radiance.xy);
    g_DNSR_Shared_1[PosInGroup.y][PosInGroup.x] = SSSR_DNSR_PackFloat16((float2)Radiance.zz);
}

void DNSR_SSSR_StoreInGroupSharedMemory(int2 PosInGroup, min16float4 RadianceWeight)
{
    g_DNSR_Shared_0[PosInGroup.y][PosInGroup.x] = SSSR_DNSR_PackFloat16((float2)RadianceWeight.xy);
    g_DNSR_Shared_1[PosInGroup.y][PosInGroup.x] = SSSR_DNSR_PackFloat16((float2)RadianceWeight.zw);
}

min16float3 DNSR_SSSR_LoadFromGroupSharedMemory(int2 Idx)
{
    uint2 PackedRadiance = uint2(g_DNSR_Shared_0[Idx.y][Idx.x], g_DNSR_Shared_1[Idx.y][Idx.x]);
    return (min16float3)SSSR_DNSR_UnpackFloat16_4(PackedRadiance).xyz;
}

min16float4 DNSR_SSSR_LoadFromGroupSharedMemoryRaw(int2 Idx)
{
    uint2 PackedRadiance = uint2(g_DNSR_Shared_0[Idx.y][Idx.x], g_DNSR_Shared_1[Idx.y][Idx.x]);
    return (min16float4)SSSR_DNSR_UnpackFloat16_4(PackedRadiance);
}

void DNSR_SSSR_InitGroupSharedMemory(int2 GlobalPos, int2 PosInGroup)
{
    // Load 16x16 region into shared memory using 4 8x8 blocks.
    int2 Offset[4] = {int2(0, 0), int2(8, 0), int2(0, 8), int2(8, 8)};

    // Intermediate storage registers to cache the result of all loads.
    min16float3 Radiance[4];

    // Start in the upper left corner of the 16x16 region.
    GlobalPos -= 4;

    // First store all loads in registers.
    for (int i = 0; i < 4; ++i)
    {
        Radiance[i] = DNSR_SSSR_LoadRadiance(GlobalPos + Offset[i]);
    }

    // Then move all registers to groupshared memory.
    for (int j = 0; j < 4; ++j)
    {
        DNSR_SSSR_StoreInGroupSharedMemory(PosInGroup + Offset[j], Radiance[j]);
    }
}

DNSR_SSSR_Moments DNSR_SSSR_EstimateLocalNeighborhoodInGroup(int2 RemapThreadPosInGroup)
{
    DNSR_SSSR_Moments Estimate = (DNSR_SSSR_Moments)0;

    min16float AccumulatedWeight = 0;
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

float DNSR_SSSR_Dot2(float3 In)
{
    return dot(In, In);
}

void DNSR_SSSR_PickReprojection(int2 RemapGlobalThreadPos,
                                int2 RemapThreadPosInGroup,
                                UINT2 ScreenSize,
                                min16float Roughness,
                                min16float RayLength,
                                out min16float DisocclusionFactor,
                                out float2 ReprojectionUV,
                                out min16float3 Reprojection)
{
    DisocclusionFactor = 0.0;
    ReprojectionUV = float2(-1.0f, -1.0f);
    Reprojection = (min16float3)0.0;

    DNSR_SSSR_Moments LocalNeighborhood = DNSR_SSSR_EstimateLocalNeighborhoodInGroup(RemapThreadPosInGroup);

    float2 ScreenUV = (float2(RemapGlobalThreadPos) + 0.5f) / float2(ScreenSize);
    min16float3 NormalWS = (min16float3)SSSR_DNSR_LoadNormalWS(RemapGlobalThreadPos, GBuffer3Index);
    float RawDepth = DNSR_SSSR_LoadDepth(RemapGlobalThreadPos);
    min16float3 HistoryNormalWS;
    float HistoryLinearDepth;

    {
        const float2 MotionVector = SSSR_DNSR_LoadMotionVector(RemapGlobalThreadPos);
        const float2 SurfaceReprojectionUV = SSSR_DNSR_GetSurfaceReprojectionUV(ScreenUV, MotionVector);
        const float2 HitReprojectionUV = SSSR_DNSR_GetHitParallaxReprojectionUV(
            ScreenUV,
            RawDepth,
            (float)RayLength,
            projMatrix_I,
            viewMatrix_I,
            preViewProjMatrix);
        const min16float3 SurfaceNormalWS = (min16float3)SSSR_DNSR_SampleNormalWS(
            SurfaceReprojectionUV,
            g_NormalHistoryTexIndex);
        const min16float3 HitNormalWS = (min16float3)SSSR_DNSR_SampleNormalWS(
            HitReprojectionUV,
            g_NormalHistoryTexIndex);
        const min16float3 SurfaceHistory = DNSR_SSSR_SampleRadianceHistory(SurfaceReprojectionUV);
        const min16float3 HitHistory = DNSR_SSSR_SampleRadianceHistory(HitReprojectionUV);
        const float HitNormalSimilarity = dot(normalize((float3)HitNormalWS), normalize((float3)NormalWS));
        const float SurfaceNormalSimilarity = dot(normalize((float3)SurfaceNormalWS), normalize((float3)NormalWS));
        const min16float HitRoughness = DNSR_SSSR_SampleRoughnessHistory(HitReprojectionUV);
        const min16float SurfaceRoughness = DNSR_SSSR_SampleRoughnessHistory(SurfaceReprojectionUV);

        if (HitNormalSimilarity > SSSR_DNSR_REPROJECTION_NORMAL_SIMILARITY_THRESHOLD
            && HitNormalSimilarity + 1.0e-3f > SurfaceNormalSimilarity
            && abs(HitRoughness - Roughness) < abs(SurfaceRoughness - Roughness) + 1.0e-3f)
        {
            HistoryNormalWS = HitNormalWS;
            float HitHistoryRawDepth = DNSR_SSSR_SampleDepthHistory(HitReprojectionUV);
            HistoryLinearDepth = SSSR_DNSR_GetLinearDepth(HitHistoryRawDepth);
            ReprojectionUV = HitReprojectionUV;
            Reprojection = HitHistory;
        }
        else
        {
            // Reject surface reprojection based on simple distance to local neighborhood mean.
            if (DNSR_SSSR_Dot2((float3)(SurfaceHistory - LocalNeighborhood.Mean)) <
                SSSR_DNSR_REPROJECT_SURFACE_DISCARD_VARIANCE_WEIGHT * length((float3)LocalNeighborhood.Variance))
            {
                HistoryNormalWS = SurfaceNormalWS;
                float SurfaceHistoryRawDepth = DNSR_SSSR_SampleDepthHistory(SurfaceReprojectionUV);
                HistoryLinearDepth = SSSR_DNSR_GetLinearDepth(SurfaceHistoryRawDepth);
                ReprojectionUV = SurfaceReprojectionUV;
                Reprojection = SurfaceHistory;
            }
            else
            {
                DisocclusionFactor = 0.0;
                return;
            }
        }
    }

    float LinearDepth = SSSR_DNSR_GetLinearDepth(RawDepth);

    // Determine disocclusion factor based on history.
    DisocclusionFactor = (min16float)SSSR_DNSR_GetDisocclusionFactor(
        (float3)NormalWS,
        (float3)HistoryNormalWS,
        LinearDepth,
        HistoryLinearDepth);

    if (DisocclusionFactor > SSSR_DNSR_DISOCCLUSION_THRESHOLD) // Early out, good enough
    {
        return;
    }

    // Try to find the closest sample in the 3x3 vicinity if not convinced of a disocclusion.
    if (DisocclusionFactor < SSSR_DNSR_DISOCCLUSION_THRESHOLD)
    {
        float2 ClosestUV = ReprojectionUV;
        float2 DuDv = 1.0f / float2(ScreenSize);
        const int SearchRadius = 1;
        for (int y = -SearchRadius; y <= SearchRadius; ++y)
        {
            for (int x = -SearchRadius; x <= SearchRadius; ++x)
            {
                float2 NeighborUV = ReprojectionUV + float2(x, y) * DuDv;
                min16float3 NeighborHistoryNormalWS = (min16float3)SSSR_DNSR_SampleNormalWS(
                    NeighborUV,
                    g_NormalHistoryTexIndex);
                float NeighborHistoryRawDepth = DNSR_SSSR_SampleDepthHistory(NeighborUV);
                float NeighborHistoryLinearDepth = SSSR_DNSR_GetLinearDepth(NeighborHistoryRawDepth);
                min16float Weight = (min16float)SSSR_DNSR_GetDisocclusionFactor(
                    (float3)NormalWS,
                    (float3)NeighborHistoryNormalWS,
                    LinearDepth,
                    NeighborHistoryLinearDepth);
                if (Weight > DisocclusionFactor)
                {
                    DisocclusionFactor = Weight;
                    ClosestUV = NeighborUV;
                    ReprojectionUV = ClosestUV;
                }
            }
        }
        Reprojection = DNSR_SSSR_SampleRadianceHistory(ReprojectionUV);
    }

    // Rare slow path - triggered only on the edges.
    // Reconstruct a clean sample from the 2x2 texel neighborhood to avoid bilinear edge leaks.
    if (DisocclusionFactor < SSSR_DNSR_DISOCCLUSION_THRESHOLD)
    {
        float2 TexelPos = float2(ScreenSize) * ReprojectionUV - 0.5f;
        float2 FracUV = frac(TexelPos);
        int2 ReprojectTexelCoords = int2(floor(TexelPos));

        min16float3 Reprojection00 = DNSR_SSSR_LoadRadianceHistory(ReprojectTexelCoords + int2(0, 0));
        min16float3 Reprojection10 = DNSR_SSSR_LoadRadianceHistory(ReprojectTexelCoords + int2(1, 0));
        min16float3 Reprojection01 = DNSR_SSSR_LoadRadianceHistory(ReprojectTexelCoords + int2(0, 1));
        min16float3 Reprojection11 = DNSR_SSSR_LoadRadianceHistory(ReprojectTexelCoords + int2(1, 1));

        min16float3 Normal00 = DNSR_SSSR_LoadNormalWSHistory(ReprojectTexelCoords + int2(0, 0));
        min16float3 Normal10 = DNSR_SSSR_LoadNormalWSHistory(ReprojectTexelCoords + int2(1, 0));
        min16float3 Normal01 = DNSR_SSSR_LoadNormalWSHistory(ReprojectTexelCoords + int2(0, 1));
        min16float3 Normal11 = DNSR_SSSR_LoadNormalWSHistory(ReprojectTexelCoords + int2(1, 1));

        float Depth00 = SSSR_DNSR_GetLinearDepth(DNSR_SSSR_LoadDepthHistory(ReprojectTexelCoords + int2(0, 0)));
        float Depth10 = SSSR_DNSR_GetLinearDepth(DNSR_SSSR_LoadDepthHistory(ReprojectTexelCoords + int2(1, 0)));
        float Depth01 = SSSR_DNSR_GetLinearDepth(DNSR_SSSR_LoadDepthHistory(ReprojectTexelCoords + int2(0, 1)));
        float Depth11 = SSSR_DNSR_GetLinearDepth(DNSR_SSSR_LoadDepthHistory(ReprojectTexelCoords + int2(1, 1)));

        const float HalfThreshold = SSSR_DNSR_DISOCCLUSION_THRESHOLD * 0.5f;
        min16float4 Weights;
        Weights.x = SSSR_DNSR_GetDisocclusionFactor((float3)NormalWS, (float3)Normal00, LinearDepth, Depth00) > HalfThreshold ? (min16float)1.0 : (min16float)0.0;
        Weights.y = SSSR_DNSR_GetDisocclusionFactor((float3)NormalWS, (float3)Normal10, LinearDepth, Depth10) > HalfThreshold ? (min16float)1.0 : (min16float)0.0;
        Weights.z = SSSR_DNSR_GetDisocclusionFactor((float3)NormalWS, (float3)Normal01, LinearDepth, Depth01) > HalfThreshold ? (min16float)1.0 : (min16float)0.0;
        Weights.w = SSSR_DNSR_GetDisocclusionFactor((float3)NormalWS, (float3)Normal11, LinearDepth, Depth11) > HalfThreshold ? (min16float)1.0 : (min16float)0.0;

        // Mix occlusion mask with bilinear weights.
        Weights.x = Weights.x * (min16float)((1.0f - FracUV.x) * (1.0f - FracUV.y));
        Weights.y = Weights.y * (min16float)(FracUV.x * (1.0f - FracUV.y));
        Weights.z = Weights.z * (min16float)((1.0f - FracUV.x) * FracUV.y);
        Weights.w = Weights.w * (min16float)(FracUV.x * FracUV.y);

        min16float WeightSum = max(Weights.x + Weights.y + Weights.z + Weights.w, (min16float)1.0e-3);
        Weights /= WeightSum;

        Reprojection = Reprojection00 * Weights.x + Reprojection10 * Weights.y +
                       Reprojection01 * Weights.z + Reprojection11 * Weights.w;
        float BilinearHistoryLinearDepth = Depth00 * Weights.x + Depth10 * Weights.y +
                                           Depth01 * Weights.z + Depth11 * Weights.w;
        float3 BilinearHistoryNormalWS = (float3)(Normal00 * Weights.x + Normal10 * Weights.y +
                                                  Normal01 * Weights.z + Normal11 * Weights.w);
        DisocclusionFactor = (min16float)SSSR_DNSR_GetDisocclusionFactor(
            (float3)NormalWS,
            BilinearHistoryNormalWS,
            LinearDepth,
            BilinearHistoryLinearDepth);
    }

    DisocclusionFactor = DisocclusionFactor < SSSR_DNSR_DISOCCLUSION_THRESHOLD ? (min16float)0.0 : DisocclusionFactor;
}

void DNSR_Reproject(UINT2 RemapThreadPosInGroup, UINT2 RemapGlobalThreadPos)
{
    const UINT2 ScreenSize = (UINT2)g_TargetSize.xy;
    const int2 PixelPos = (int2)RemapGlobalThreadPos;
    const bool bOutOfBounds = any(RemapGlobalThreadPos >= ScreenSize);

    DNSR_SSSR_InitGroupSharedMemory(PixelPos, (int2)RemapThreadPosInGroup);
    GroupMemoryBarrierWithGroupSync();
    RemapThreadPosInGroup += 4; // Center threads in groupshared memory

    min16float NumSamples = (min16float)0.0;
    min16float Roughness = bOutOfBounds ? (min16float)1.0 : DNSR_SSSR_LoadRoughness(PixelPos);
    min16float3 Radiance = bOutOfBounds ? (min16float3)0.0 : DNSR_SSSR_LoadRadiance(PixelPos);
    const min16float RayLength = bOutOfBounds ? (min16float)0.0 : DNSR_SSSR_LoadRayLength(PixelPos);

    if (!bOutOfBounds && SSSR_DNSR_IsGlossyReflection((float)Roughness, g_RoughnessThreshold))
    {
        if (g_HasHistory == 0u)
        {
            DNSR_SSSR_StoreRadianceReprojected(PixelPos, (min16float3)0.0);
            DNSR_SSSR_StoreVariance(PixelPos, (min16float)1.0);
            DNSR_SSSR_StoreNumSamples(PixelPos, (min16float)1.0);
        }
        else
        {
            min16float DisocclusionFactor;
            float2 ReprojectionUV;
            min16float3 Reprojection;
            DNSR_SSSR_PickReprojection(PixelPos,
                                       (int2)RemapThreadPosInGroup,
                                       ScreenSize,
                                       Roughness,
                                       RayLength,
                                       /* out */
                                       DisocclusionFactor,
                                       /* out */
                                       ReprojectionUV,
                                       /* out */
                                       Reprojection);

            if (all(ReprojectionUV > 0.0f) && all(ReprojectionUV < 1.0f))
            {
                min16float PrevVariance = DNSR_SSSR_SampleVarianceHistory(ReprojectionUV);
                NumSamples = DNSR_SSSR_SampleNumSamplesHistory(ReprojectionUV) * DisocclusionFactor;
                min16float MaxSamplesForRoughness = (min16float)max(
                    8.0f,
                    (float)g_MaxAccumulatedSamples * SSSR_DNSR_SamplesForRoughness((float)Roughness));
                NumSamples = min(MaxSamplesForRoughness, NumSamples + (min16float)1.0);
                min16float NewVariance = (min16float)SSSR_DNSR_ComputeTemporalVariance(
                    (float3)Reprojection,
                    (float3)Radiance);

                if (DisocclusionFactor < SSSR_DNSR_DISOCCLUSION_THRESHOLD)
                {
                    DNSR_SSSR_StoreRadianceReprojected(PixelPos, (min16float3)0.0);
                    DNSR_SSSR_StoreVariance(PixelPos, (min16float)1.0);
                    DNSR_SSSR_StoreNumSamples(PixelPos, (min16float)1.0);
                }
                else
                {
                    min16float VarianceMix = lerp(
                        NewVariance,
                        PrevVariance,
                        (min16float)1.0 / max(NumSamples, (min16float)1.0));
                    DNSR_SSSR_StoreRadianceReprojected(PixelPos, Reprojection);
                    DNSR_SSSR_StoreVariance(PixelPos, VarianceMix);
                    DNSR_SSSR_StoreNumSamples(PixelPos, NumSamples);
                    // Mix in reprojection for radiance mip stability.
                    Radiance = lerp(Radiance, Reprojection, (min16float)0.3);
                }
            }
            else
            {
                DNSR_SSSR_StoreRadianceReprojected(PixelPos, (min16float3)0.0);
                DNSR_SSSR_StoreVariance(PixelPos, (min16float)1.0);
                DNSR_SSSR_StoreNumSamples(PixelPos, (min16float)1.0);
            }
        }
    }
    else if (!bOutOfBounds)
    {
        DNSR_SSSR_StoreRadianceReprojected(PixelPos, (min16float3)0.0);
        DNSR_SSSR_StoreVariance(PixelPos, (min16float)0.0);
        DNSR_SSSR_StoreNumSamples(PixelPos, (min16float)0.0);
    }

    // Downsample 8x8 -> 1 average radiance using groupshared memory.
    min16float Weight = (min16float)SSSR_DNSR_GetLuminanceWeight((float3)Radiance);
    Radiance *= Weight;
    if (bOutOfBounds || any(isinf(Radiance)) || any(isnan(Radiance)) || Weight > (min16float)1.0e3)
    {
        Radiance = (min16float3)0.0;
        Weight = (min16float)0.0;
    }

    // Sync before reusing groupshared memory (prevents WAR hazard on Wave32 / Warp32 GPUs).
    GroupMemoryBarrierWithGroupSync();

    RemapThreadPosInGroup -= 4; // Restore to [0..7, 0..7]

    DNSR_SSSR_StoreInGroupSharedMemory((int2)RemapThreadPosInGroup, min16float4(Radiance, Weight));
    GroupMemoryBarrierWithGroupSync();

    for (int Step = 2; Step <= 8; Step *= 2)
    {
        int ox = (int)RemapThreadPosInGroup.x * Step;
        int oy = (int)RemapThreadPosInGroup.y * Step;
        int ix = ox + Step / 2;
        int iy = oy + Step / 2;
        if (ix < 8 && iy < 8)
        {
            min16float4 RadWeight00 = DNSR_SSSR_LoadFromGroupSharedMemoryRaw(int2(ox, oy));
            min16float4 RadWeight10 = DNSR_SSSR_LoadFromGroupSharedMemoryRaw(int2(ox, iy));
            min16float4 RadWeight01 = DNSR_SSSR_LoadFromGroupSharedMemoryRaw(int2(ix, oy));
            min16float4 RadWeight11 = DNSR_SSSR_LoadFromGroupSharedMemoryRaw(int2(ix, iy));
            min16float4 Sum = RadWeight00 + RadWeight01 + RadWeight10 + RadWeight11;
            DNSR_SSSR_StoreInGroupSharedMemory(int2(ox, oy), Sum);
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (all(RemapThreadPosInGroup == 0))
    {
        min16float4 Sum = DNSR_SSSR_LoadFromGroupSharedMemoryRaw(int2(0, 0));
        min16float WeightAcc = max(Sum.w, (min16float)1.0e-3);
        float3 RadianceAvg = SSSR_DNSR_SanitizeRadiance((float3)Sum.xyz / (float)WeightAcc);
        DNSR_SSSR_StoreAverageRadiance(PixelPos / 8, RadianceAvg);
    }
}

SSSR_DENOISE_THREAD_GROUP
void DoReproject(UINT3 GroupPos : SV_GroupID,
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

    DNSR_Reproject(RemapThreadPosInGroup, RemapGlobalThreadPos);
}