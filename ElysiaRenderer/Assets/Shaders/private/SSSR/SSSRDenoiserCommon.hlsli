#ifndef SSSR_DENOISER_COMMON_HLSLI
#define SSSR_DENOISER_COMMON_HLSLI

#include "private\Common.hlsl"
#include "private\ShadingCommon.hlsl"
#include "private\SSSR\SSSRCommon.hlsli"

// ============================================================================
// AMD FidelityFX Reflections Denoiser parameters adapted for ElysiaDX12
// Engine conventions:
//   - Row-vector matrix math: mul(float4(v, 1), mat)
//   - Reversed-Z depth buffer: near = 1.0, far = 0.0, LinearEyeDepth > 0
//   - GBuffer5 motion vector: (currScreenUV - prevScreenUV) in [0, 1] UV space
//   - Tile list buffer: StructuredBuffer<UINT> / RWStructuredBuffer<UINT>
// ============================================================================

#ifndef SSSR_DENOISE_GROUP_SIZE
#define SSSR_DENOISE_GROUP_SIZE 8
#endif

#define SSSR_DNSR_LOCAL_NEIGHBORHOOD_RADIUS               4
#define SSSR_DNSR_GAUSSIAN_K                              3.0f
#define SSSR_DNSR_RADIANCE_WEIGHT_BIAS                    0.6f
#define SSSR_DNSR_RADIANCE_WEIGHT_VARIANCE_K              0.1f
#define SSSR_DNSR_AVG_RADIANCE_LUMINANCE_WEIGHT           0.3f
#define SSSR_DNSR_PREFILTER_VARIANCE_WEIGHT               4.4f
#define SSSR_DNSR_PREFILTER_VARIANCE_BIAS                 0.1f
#define SSSR_DNSR_REPROJECT_SURFACE_DISCARD_VARIANCE_WEIGHT 1.5f
#define SSSR_DNSR_PREFILTER_NORMAL_SIGMA                  512.0f
#define SSSR_DNSR_PREFILTER_REL_DEPTH_SIGMA               32.0f
#define SSSR_DNSR_DISOCCLUSION_NORMAL_WEIGHT              1.4f
#define SSSR_DNSR_DISOCCLUSION_DEPTH_WEIGHT               1.0f
#define SSSR_DNSR_DISOCCLUSION_THRESHOLD                  0.9f
#define SSSR_DNSR_REPROJECTION_NORMAL_SIMILARITY_THRESHOLD 0.9999f
#define SSSR_DNSR_FP16_MAX                                65504.0f

// ----------------------------------------------------------------------------
// Classification & tile coordinate helpers
// ----------------------------------------------------------------------------

bool SSSR_DNSR_IsGlossyReflection(float roughness, float roughnessThreshold)
{
    return roughness < roughnessThreshold;
}

bool SSSR_DNSR_NeedsDenoiser(float roughness, float roughnessThreshold)
{
    return SSSR_DNSR_IsGlossyReflection(roughness, roughnessThreshold) && !SSSR_IsMirrorReflection(roughness);
}

float SSSR_DNSR_SamplesForRoughness(float roughness)
{
    return 1.0f - exp(-saturate(roughness) * 100.0f);
}

UINT SSSR_DNSR_PackTileCoord(UINT2 tileOrigin)
{
    return ((tileOrigin.y & 0xFFFFu) << 16u) | (tileOrigin.x & 0xFFFFu);
}

UINT2 SSSR_DNSR_UnpackTileCoord(UINT packedCoord)
{
    return UINT2(packedCoord & 0xFFFFu, (packedCoord >> 16u) & 0xFFFFu);
}

UINT2 SSSR_DNSR_LoadDenoiserTileOrigin(UINT tileListBufferIndex, UINT tileIndex)
{
    StructuredBuffer<UINT> tileList = ResourceDescriptorHeap[tileListBufferIndex];
    return SSSR_DNSR_UnpackTileCoord(tileList[tileIndex]);
}

void SSSR_DNSR_GetDenoiserDispatchCoord(UINT tileListBufferIndex,
                                        UINT groupID,
                                        UINT groupIndex,
                                        out UINT2 dispatchThreadID,
                                        out UINT2 remappedGroupThreadID)
{
    UINT2 tileOrigin = SSSR_DNSR_LoadDenoiserTileOrigin(tileListBufferIndex, groupID);
    remappedGroupThreadID = SSSR_RemapLane8x8(groupIndex);
    dispatchThreadID = tileOrigin + remappedGroupThreadID;
}

UINT2 SSSR_DNSR_RoundUp8(UINT2 screenSize)
{
    return (screenSize + 7u) & ~7u;
}

float2 SSSR_DNSR_GetAverageRadianceUV(UINT2 pixelPos, UINT2 screenSize)
{
    return (float2(pixelPos) + 0.5f) / float2(SSSR_DNSR_RoundUp8(screenSize));
}

int2 SSSR_DNSR_ClampPixelCoord(int2 coord, UINT2 screenSize)
{
    int2 maxCoord = max(int2(screenSize) - int2(1, 1), int2(0, 0));
    return clamp(coord, int2(0, 0), maxCoord);
}

// ----------------------------------------------------------------------------
// Engine-aligned depth, normal, motion vector & reprojection helpers
// ----------------------------------------------------------------------------

bool SSSR_DNSR_IsSkyDepth(float rawDepth)
{
    return Linear01Depth(rawDepth, g_ZBufferParams) >= 0.999f;
}

float SSSR_DNSR_GetLinearDepth(float rawDepth)
{
    return max(LinearEyeDepth(rawDepth, g_ZBufferParams), 1e-4f);
}

float3 SSSR_DNSR_DecodeNormalSafe(float3 encodedNormal)
{
    float3 n = DecodeNormal(encodedNormal);
    float lenSq = dot(n, n);
    return lenSq > 1e-8f ? (n * rsqrt(lenSq)) : float3(0.0f, 1.0f, 0.0f);
}

float3 SSSR_DNSR_LoadNormalWS(int2 pixelPos, UINT normalTexIndex)
{
    return SSSR_DNSR_DecodeNormalSafe(LoadTexture2D(normalTexIndex, pixelPos).xyz);
}

float3 SSSR_DNSR_SampleNormalWS(float2 uv, UINT normalTexIndex)
{
    return SSSR_DNSR_DecodeNormalSafe(SampleTexture2D_LOD(normalTexIndex, uv, ClampLinearSampler, 0.0f).xyz);
}

float2 SSSR_DNSR_LoadMotionVector(int2 pixelPos)
{
    // Elysia GBuffer5 stores (currScreenUV - prevScreenUV) directly in [0, 1] UV space.
    return LoadTexture2D(GBuffer5Index, pixelPos).rg;
}

float3 SSSR_DNSR_ScreenUVToViewPos(float2 uv, float rawDepth, Matrix invProjMatrix)
{
    return ComputeViewSpacePosition(uv, rawDepth, invProjMatrix);
}

float3 SSSR_DNSR_ViewPosToWorldPos(float3 viewPos, Matrix invViewMatrix)
{
    return mul(float4(viewPos, 1.0f), invViewMatrix).xyz;
}

float3 SSSR_DNSR_WorldPosToScreenUV(float3 worldPos, Matrix viewProjMat)
{
    float4 projected = mul(float4(worldPos, 1.0f), viewProjMat);
    if (projected.w <= 1e-6f)
        return float3(-1.0f, -1.0f, 0.0f);

    float3 ndc = projected.xyz / projected.w;
    float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    return float3(uv, ndc.z);
}

float2 SSSR_DNSR_GetSurfaceReprojectionUV(float2 uv, float2 motionVector)
{
    return uv - motionVector;
}

float2 SSSR_DNSR_GetHitParallaxReprojectionUV(float2 uv,
                                              float rawDepth,
                                              float reflectedRayLength,
                                              Matrix invProjMatrix,
                                              Matrix invViewMatrix,
                                              Matrix prevViewProjMatrix)
{
    float3 viewSpacePos = SSSR_DNSR_ScreenUVToViewPos(uv, rawDepth, invProjMatrix);
    float surfaceDist = length(viewSpacePos);
    if (surfaceDist <= 1e-5f)
        return float2(-1.0f, -1.0f);

    float totalRayLength = surfaceDist + max(reflectedRayLength, 0.0f);
    float3 virtualHitVS = (viewSpacePos / surfaceDist) * totalRayLength;
    float3 virtualHitWS = SSSR_DNSR_ViewPosToWorldPos(virtualHitVS, invViewMatrix);
    return SSSR_DNSR_WorldPosToScreenUV(virtualHitWS, prevViewProjMatrix).xy;
}

// ----------------------------------------------------------------------------
// Signal statistics, weighting, clipping & safe FP16 packing
// ----------------------------------------------------------------------------

float3 SSSR_DNSR_SanitizeRadiance(float3 radiance)
{
    if (any(isnan(radiance)) || any(isinf(radiance)))
        return 0.0f;
    return max(radiance, 0.0f);
}

float SSSR_DNSR_Luminance(float3 color)
{
    return max(dot(max(color, 0.0f), float3(0.299f, 0.587f, 0.114f)), 0.001f);
}

float SSSR_DNSR_ComputeTemporalVariance(float3 historyRadiance, float3 currentRadiance)
{
    float historyLuma = SSSR_DNSR_Luminance(historyRadiance);
    float currentLuma = SSSR_DNSR_Luminance(currentRadiance);
    float diff = abs(historyLuma - currentLuma) / max(max(historyLuma, currentLuma), 0.5f);
    return diff * diff;
}

float SSSR_DNSR_GetLuminanceWeight(float3 val)
{
    float luma = SSSR_DNSR_Luminance(val);
    return max(exp(-luma * SSSR_DNSR_AVG_RADIANCE_LUMINANCE_WEIGHT), 1.0e-2f);
}

float SSSR_DNSR_LocalNeighborhoodKernelWeight(float offset)
{
    const float radius = float(SSSR_DNSR_LOCAL_NEIGHBORHOOD_RADIUS) + 1.0f;
    return exp(-SSSR_DNSR_GAUSSIAN_K * (offset * offset) / (radius * radius));
}

float SSSR_DNSR_GetDisocclusionFactor(float3 normal,
                                      float3 historyNormal,
                                      float linearDepth,
                                      float historyLinearDepth)
{
    float normalDiff = abs(1.0f - max(0.0f, dot(normal, historyNormal)));
    float relDepthDiff = abs(historyLinearDepth - linearDepth) / max(linearDepth, 1e-4f);
    return exp(-normalDiff * SSSR_DNSR_DISOCCLUSION_NORMAL_WEIGHT) *
           exp(-relDepthDiff * SSSR_DNSR_DISOCCLUSION_DEPTH_WEIGHT);
}

float SSSR_DNSR_GetEdgeStoppingNormalWeight(float3 normalP, float3 normalQ)
{
    return pow(max(dot(normalP, normalQ), 0.0f), SSSR_DNSR_PREFILTER_NORMAL_SIGMA);
}

// Relative eye-depth edge stopping (scale-invariant across near and far geometry).
float SSSR_DNSR_GetEdgeStoppingDepthWeight(float centerLinearDepth, float neighborLinearDepth)
{
    float relDepthDiff = abs(centerLinearDepth - neighborLinearDepth) / max(centerLinearDepth, 1e-4f);
    return exp(-relDepthDiff * SSSR_DNSR_PREFILTER_REL_DEPTH_SIGMA);
}

float SSSR_DNSR_GetRadianceWeight(float3 centerRadiance, float3 neighborRadiance, float variance)
{
    float scale = SSSR_DNSR_RADIANCE_WEIGHT_BIAS + variance * SSSR_DNSR_RADIANCE_WEIGHT_VARIANCE_K;
    return max(exp(-scale * length(centerRadiance - neighborRadiance)), 1.0e-2f);
}

float3 SSSR_DNSR_ClipAABB(float3 aabbMin, float3 aabbMax, float3 prevSample)
{
    float3 aabbCenter = 0.5f * (aabbMax + aabbMin);
    float3 extentClip = 0.5f * (aabbMax - aabbMin) + 0.001f;

    float3 colorVector = prevSample - aabbCenter;
    float3 colorVectorClip = abs(colorVector / extentClip);
    float maxAbsUnit = max(max(colorVectorClip.x, colorVectorClip.y), colorVectorClip.z);

    if (maxAbsUnit > 1.0f)
        return aabbCenter + colorVector / maxAbsUnit;
    return prevSample;
}

uint SSSR_DNSR_PackFloat16(float2 v)
{
    float2 clamped = clamp(v, -SSSR_DNSR_FP16_MAX, SSSR_DNSR_FP16_MAX);
    uint2 p = f32tof16(clamped);
    return p.x | (p.y << 16u);
}

float2 SSSR_DNSR_UnpackFloat16(uint packed)
{
    return f16tof32(uint2(packed & 0xFFFFu, packed >> 16u));
}

uint2 SSSR_DNSR_PackFloat16_4(float4 v)
{
    return uint2(SSSR_DNSR_PackFloat16(v.xy), SSSR_DNSR_PackFloat16(v.zw));
}

float4 SSSR_DNSR_UnpackFloat16_4(uint2 packed)
{
    return float4(SSSR_DNSR_UnpackFloat16(packed.x), SSSR_DNSR_UnpackFloat16(packed.y));
}

#endif
