#include "private\ShadingCommon.hlsl"
#include "private\SSSR\SSSRCommon.hlsli"
#include "private\SpecularIBLCommon.hlsli"

cbuffer PassConstant : register(b0, perPassSpace)
{
    Matrix viewMatrix;
    Matrix viewMatrix_I;
    Matrix projMatrix;
    Matrix projMatrix_I;
    Matrix viewProjMatrix;
    Matrix viewProjMatrix_I;

    float4 g_TargetSize;
    float g_RoughnessThreshold;
    float g_TemporalVarianceThreshold;
    uint g_SamplesPerQuad;
    UINT g_HasHistory;
    UINT g_VarianceGuidedTracingEnable;

    UINT g_RayCounterBufferIndex;
    UINT g_RayListBufferIndex;
    UINT g_DenoiserTileListBufferIndex;
    UINT g_VarianceHistoryTexIndex;
    UINT g_IntersectionOutputTexIndex;
    UINT g_IntersectionArgsBufferIndex;
    UINT g_ExtractedRoughnessTexIndex;
    UINT g_TileClassifyDebugTexIndex;
    UINT g_TileClassifyDebugView;

    UINT g_PrefilteredEnvMapIndex;
    UINT g_PreExposureScaleBufferIndex;
    UINT g_PreExposureEnable;
}

#ifndef SSSR_TILE_CLASSIFY_GROUP_SIZE
#define SSSR_TILE_CLASSIFY_GROUP_SIZE 8
#endif

#ifndef SSSR_INTERSECT_ARGS_GROUP_SIZE
#define SSSR_INTERSECT_ARGS_GROUP_SIZE 1
#endif

#ifndef SSSR_INTERSECT_GROUP_SIZE
#define SSSR_INTERSECT_GROUP_SIZE 8
#endif

#define SSSR_TILE_CLASSIFY_THREAD_GROUP [numthreads(SSSR_TILE_CLASSIFY_GROUP_SIZE, SSSR_TILE_CLASSIFY_GROUP_SIZE, 1)]
#define SSSR_INTERSECT_ARGS_THREAD_GROUP [numthreads(SSSR_INTERSECT_ARGS_GROUP_SIZE, SSSR_INTERSECT_ARGS_GROUP_SIZE, 1)]
#define SSSR_INTERSECT_THREAD_COUNT (SSSR_INTERSECT_GROUP_SIZE * SSSR_INTERSECT_GROUP_SIZE)

#define SSSR_TILE_CLASSIFY_DEBUG_CLASSIFICATION 0
#define SSSR_TILE_CLASSIFY_DEBUG_COPY_FLAGS 1
// Sentinel from SSSRPass when TileClassify debug is off - skip UAV writes.
#define SSSR_TILE_CLASSIFY_DEBUG_DISABLED 0xFFFFFFFFu

groupshared uint g_TileCount;

float GetRoughness(UINT2 LoadPos)
{
    return LoadTexture2D(GBuffer1Index, LoadPos).b;
}

float GetSceneDepth(UINT2 LoadPos)
{
    return LoadTexture2D(OpaqueDepthIndex, LoadPos).r;
}

bool IsDepthMatch(float Linear01SceneDepth)
{
    return Linear01SceneDepth < 0.999f;
}

bool IsRoughnessMatch(float Roughness)
{
    return Roughness < g_RoughnessThreshold;
}

bool IsShootRay(UINT2 PixelPos)
{
    switch (g_SamplesPerQuad)
    {
    case 1:
        return (((PixelPos.x & 1) | (PixelPos.y & 1)) == 0);
    case 2:
        return (PixelPos.x & 1) == (PixelPos.y & 1);
    case 4:
        return true;
    default:
        return true;
    }
}

void IncrementRayCounter(UINT AddValue, out UINT SourceValue)
{
    RWStructuredBuffer<UINT> RayCounterBuffer = ResourceDescriptorHeap[g_RayCounterBufferIndex];
    InterlockedAdd(RayCounterBuffer[0], AddValue, SourceValue);
}

void StoreRay(UINT RayIndex, UINT2 RayPos, bool bCopyHorizonal, bool bCopyVertical, bool bCopyDiagonal)
{
    RWStructuredBuffer<UINT> RayListBuffer = ResourceDescriptorHeap[g_RayListBufferIndex];
    UINT PackData = PackRayData(RayPos, bCopyHorizonal, bCopyVertical, bCopyDiagonal);
    RayListBuffer[RayIndex] = PackData;
}

void StoreDenoiserTile(int index, uint2 tile_coord)
{
    RWStructuredBuffer<UINT> DenoiserTileListBuffer = ResourceDescriptorHeap[g_DenoiserTileListBufferIndex];
    DenoiserTileListBuffer[index] = ((tile_coord.y & 0xffffu) << 16) | ((tile_coord.x & 0xffffu) << 0);
}

void SampleEnvironment(UINT2 ReadPos, float Roughness)
{
    float2 sampleUV = ((float2)ReadPos + 0.5f) * g_TargetSize.zw;
    float sampleDepth = LoadTexture2D(OpaqueDepthIndex, ReadPos).r;

    float3 normalWS = normalize(DecodeNormal(LoadTexture2D(GBuffer3Index, ReadPos).xyz));
    float3 positionWS = ComputeWorldSpacePosition(sampleUV, sampleDepth, viewProjMatrix_I);
    float3 specularIBL = SamplePrefilteredEnv(g_PrefilteredEnvMapIndex, positionWS, normalWS, Roughness);
    float preExposureScale = GetSpecularPreExposureScale(g_PreExposureScaleBufferIndex, g_PreExposureEnable);

    RWTexture2D<float4> IntersectionOutputTex = ResourceDescriptorHeap[g_IntersectionOutputTexIndex];
    // Alpha 0 marks pure env IBL fallback; Composite reads and applies Split-Sum BRDF without SSR double-counting.
    IntersectionOutputTex[ReadPos] = float4(specularIBL * preExposureScale, 0.0f);
}

void IncrementDenoiserTileCounter(out uint original_value)
{
    RWStructuredBuffer<UINT> RayCounterBuffer = ResourceDescriptorHeap[g_RayCounterBufferIndex];
    InterlockedAdd(RayCounterBuffer[2], 1, original_value);
}

void SaveRoughness(UINT2 SavePos, float Roughness)
{
    RWTexture2D<float> ExtractedRoughnessTex = ResourceDescriptorHeap[g_ExtractedRoughnessTexIndex];
    ExtractedRoughnessTex[SavePos] = Roughness;
}

void WriteTileClassifyDebug(UINT2 WritePos,
                            bool bValid,
                            bool bShootRay,
                            bool bSampleEnvironment,
                            bool bCopyHorizonal,
                            bool bCopyVertical,
                            bool bCopyDiagonal)
{
    RWTexture2D<float4> DebugTex = ResourceDescriptorHeap[g_TileClassifyDebugTexIndex];

    float4 color = float4(0.05, 0.05, 0.05, 1.0);

    if (g_TileClassifyDebugView == SSSR_TILE_CLASSIFY_DEBUG_COPY_FLAGS)
    {
        if (bShootRay)
        {
            color = float4(bCopyHorizonal ? 1.0 : 0.0,
                           bCopyVertical ? 1.0 : 0.0,
                           bCopyDiagonal ? 1.0 : 0.0,
                           1.0);
        }
        else if (bSampleEnvironment)
        {
            color = float4(0.15, 0.15, 0.35, 1.0);
        }
        else if (bValid)
        {
            color = float4(0.35, 0.35, 0.1, 1.0);
        }
    }
    else
    {
        // Classification: sky/invalid=dark, env=blue, shoot=red, copy-candidate=yellow
        if (bShootRay)
            color = float4(1.0, 0.2, 0.2, 1.0);
        else if (bValid)
            color = float4(1.0, 0.9, 0.2, 1.0);
        else if (bSampleEnvironment)
            color = float4(0.2, 0.45, 1.0, 1.0);
    }

    DebugTex[WritePos] = color;
}

void TileClassify(UINT2 ReadPos, UINT2 WritePos, UINT2 GroupThreadID)
{
    g_TileCount = 0;

    bool IsFirstThread = WaveIsFirstLane();

    float Roughness = GetRoughness(ReadPos);
    float SceneDepth = GetSceneDepth(ReadPos);
    float Linear01SceneDepth = Linear01Depth(SceneDepth, g_ZBufferParams);
    UINT ShadingModelID = DecodeMaterialFlags(LoadTexture2D(GBuffer0Index, ReadPos).a);

    bool bOutWorkArea = SSSR_IsThreadOutWorkArea(ReadPos, g_TargetSize);
    bool bShadingModelMatch = ShouldReceiveSpecularIndirect(ShadingModelID);
    bool bDepthMatch = IsDepthMatch(Linear01SceneDepth) && bShadingModelMatch;
    bool bRoughnessMatch = IsRoughnessMatch(Roughness);

    bool bValid = !bOutWorkArea && bDepthMatch && bRoughnessMatch;
    bool bIsBase = IsShootRay(ReadPos);
    bool bIsMirror = bValid && SSSR_IsMirrorReflection(Roughness);
    bool bNeedDenoiser = bValid && !bIsMirror;

    // Mirrors always trace per-pixel; glossy silhouette pixels promote if their quad base is invalid or a mirror.
    UINT BaseLane = (g_SamplesPerQuad == 1u)
                        ? (WaveGetLaneIndex() & ~3u)
                        : (bIsBase ? WaveGetLaneIndex() : (WaveGetLaneIndex() ^ 1u));
    bool bBaseProvidesCopy = (g_SamplesPerQuad == 4u) || WaveReadLaneAt(bNeedDenoiser, BaseLane);
    bool bShootRay = bValid && (bIsBase || !bNeedDenoiser || !bBaseProvidesCopy);

    // Promote pixels with high temporal variance to trace a fresh ray instead of copying from the quad base.
    if (g_HasHistory != 0u && g_VarianceGuidedTracingEnable != 0u && bNeedDenoiser && !bShootRay)
    {
        float PrevVariance = LoadTexture2D(g_VarianceHistoryTexIndex, ReadPos).r;
        if (PrevVariance > g_TemporalVarianceThreshold)
        {
            bShootRay = true;
        }
    }

    GroupMemoryBarrierWithGroupSync();
    if (bRoughnessMatch && bDepthMatch && !bOutWorkArea)
    {
        InterlockedAdd(g_TileCount, 1);
    }

    bool bCopySource = !bShootRay && bNeedDenoiser;
    bool bCopyHorizonal = g_SamplesPerQuad != 4u && bIsBase &&
                          WaveReadLaneAt(bCopySource, WaveGetLaneIndex() ^ 0b01u);
    bool bCopyVertical = g_SamplesPerQuad == 1u && bIsBase && WaveReadLaneAt(
                             bCopySource,
                             WaveGetLaneIndex() ^ 0b10u);
    bool bCopyDiagonal = g_SamplesPerQuad == 1u && bIsBase && WaveReadLaneAt(
                             bCopySource,
                             WaveGetLaneIndex() ^ 0b11u);

    UINT SumShootRayInThreadGroup = WaveActiveCountBits(bShootRay);
    UINT CurrThreadIndex = WavePrefixCountBits(bShootRay);
    UINT BaseThreadIndex = 0;
    BRANCH
    if (IsFirstThread)
    {
        IncrementRayCounter(SumShootRayInThreadGroup, BaseThreadIndex);
    }
    BaseThreadIndex = WaveReadLaneFirst(BaseThreadIndex);
    BRANCH
    if (bShootRay)
    {
        UINT RayIndex = BaseThreadIndex + CurrThreadIndex;
        StoreRay(RayIndex, ReadPos, bCopyHorizonal, bCopyVertical, bCopyDiagonal);
    }

    bool bSampleEnvironment = !bOutWorkArea && bDepthMatch && !bRoughnessMatch;
    BRANCH
    if (bSampleEnvironment)
    {
        // SampleEnvironment(ReadPos, Roughness);
    }

    GroupMemoryBarrierWithGroupSync();

    if (all(GroupThreadID == 0) && g_TileCount > 0)
    {
        uint TileOffset;
        IncrementDenoiserTileCounter(TileOffset);
        StoreDenoiserTile(TileOffset, ReadPos);
    }

    if (!bOutWorkArea)
    {
        SaveRoughness(ReadPos, Roughness);
    }

    if (!bOutWorkArea && g_TileClassifyDebugView != SSSR_TILE_CLASSIFY_DEBUG_DISABLED)
    {
        WriteTileClassifyDebug(WritePos,
                               bValid,
                               bShootRay,
                               bSampleEnvironment,
                               bCopyHorizonal,
                               bCopyVertical,
                               bCopyDiagonal);
    }
}

[numthreads(1, 1, 1)]
void ClearRayCounter()
{
    RWStructuredBuffer<UINT> RayCounterBuffer = ResourceDescriptorHeap[g_RayCounterBufferIndex];
    RayCounterBuffer[0] = 0;
    RayCounterBuffer[1] = 0;
    RayCounterBuffer[2] = 0;
    RayCounterBuffer[3] = 0;
}

SSSR_TILE_CLASSIFY_THREAD_GROUP
void DoTileClassify(UINT3 ID : SV_DispatchThreadID,
                    UINT2 groupID : SV_GroupID,
                    UINT groupIndex : SV_GroupIndex)
{
    UINT2 GroupThreadID = SSSR_RemapLane8x8(groupIndex);
    UINT2 DispathThreadID = groupID * SSSR_TILE_CLASSIFY_GROUP_SIZE + GroupThreadID;

    UINT2 ReadPos = DispathThreadID;
    UINT2 WritePos = DispathThreadID;

    TileClassify(ReadPos, WritePos, GroupThreadID);
}

SSSR_INTERSECT_ARGS_THREAD_GROUP
void DoIntersectArgs(UINT3 ID : SV_DispatchThreadID)
{
    BRANCH
    if (any(ID != 0))
    {
        return;
    }

    RWStructuredBuffer<UINT> IntersectionArgsBuffer = ResourceDescriptorHeap[g_IntersectionArgsBufferIndex];
    RWStructuredBuffer<UINT> RayCounterBuffer = ResourceDescriptorHeap[g_RayCounterBufferIndex];

    const UINT RayCount = RayCounterBuffer[0];
    const UINT TileCount = RayCounterBuffer[2];

    IntersectionArgsBuffer[0] = (RayCount + (SSSR_INTERSECT_THREAD_COUNT - 1u)) / SSSR_INTERSECT_THREAD_COUNT;
    IntersectionArgsBuffer[1] = 1;
    IntersectionArgsBuffer[2] = 1;

    IntersectionArgsBuffer[3] = TileCount;
    IntersectionArgsBuffer[4] = 1;
    IntersectionArgsBuffer[5] = 1;

    RayCounterBuffer[0] = 0;
    RayCounterBuffer[1] = RayCount;
    RayCounterBuffer[2] = 0;
    RayCounterBuffer[3] = TileCount;
}