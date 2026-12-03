#include "private\ShadingCommon.hlsl"
#include "private/DDGICommon.hlsli"

#define GROUP_SIZE 8

cbuffer PassConstant : register(b0, perPassSpace)
{
    Matrix viewMatrix;
    Matrix viewMatrix_I;
    Matrix projMatrix;
    Matrix projMatrix_I;
    Matrix viewProjMatrix;
    Matrix viewProjMatrix_I;

    float4 g_GridOrigin;
    float4 g_GridSpacing;
    float4 g_GridDimensions;
    float4 g_RandomRotation;
    float4 g_ProbeScrollOffsets;
    float4 g_ProbeScrollDelta;

    UINT g_ProbeOffsetsIndex;
    UINT g_ProbeStatesIndex;
    UINT g_StaticAABBIndex;
    UINT g_RayDataBufferIndex;
    UINT g_IrradianceTexIndex;
    UINT g_DistanceTexIndex;
    UINT g_ProbeOffsetIndexTexIndex;
    UINT g_RelocationLUTIndex;
    UINT g_GIDataBufferIndex;
    UINT g_CascadeDataBufferIndex;
    float g_DDGIBlendWeight;
    float g_ProbeIrradianceThreshold;
    float g_ProbeBrightnessThreshold;
    float g_DDGIEncodingGamma;
    UINT g_StaticAABBCount;
}

static const float PROBE_BACKFACE_THRESHOLD = 0.25f;    // % 射线撞背面视为在内部
static const float PROBE_MIN_FRONTFACE_DISTANCE = 0.3f; // % 射线撞背面视为在内部
static const float PROBE_MAX_OFFSET_FRACTION = 0.45f;   // 最大允许偏移量 (相对于Grid间距的比例, 0.5是边界, 0.45是安全区)

groupshared float3 g_RayDirection[RAYS_PER_PROBE];
groupshared float3 g_RayRadiance[RAYS_PER_PROBE];
groupshared float g_RayDistance[RAYS_PER_PROBE];

AABBData Elysia_DDGI_LoadeStaticAABB(UINT id)
{
    StructuredBuffer<AABBData> o = ResourceDescriptorHeap[g_StaticAABBIndex];
    return o[id];
}

void Elysia_DDGI_StoreProbeState(UINT id, UINT state)
{
    RWStructuredBuffer<UINT> o = ResourceDescriptorHeap[g_ProbeStatesIndex];
    o[id] = state;
}
UINT Elysia_DDGI_LoadeProbeState(UINT id)
{
    StructuredBuffer<UINT> o = ResourceDescriptorHeap[g_ProbeStatesIndex];
    return o[id];
}

void Elysia_DDGI_StoreIrradiance(uint2 id, float3 val)
{
    RWTexture2D<float4> o = ResourceDescriptorHeap[g_IrradianceTexIndex];
    o[id].rgb = val;
}
float4 Elysia_DDGI_LoadIrradiance(uint2 id)
{
    RWTexture2D<float4> o = ResourceDescriptorHeap[g_IrradianceTexIndex];
    return o[id];
}

void Elysia_DDGI_StoreDist(uint2 id, float2 val)
{
    RWTexture2D<float2> o = ResourceDescriptorHeap[g_DistanceTexIndex];
    o[id].rg = val;
}
float2 Elysia_DDGI_LoadDist(uint2 id)
{
    RWTexture2D<float2> o = ResourceDescriptorHeap[g_DistanceTexIndex];
    return o[id];
}

void DDGI_Store_Probe_Offset_Index(UINT2 id, uint value)
{
    RWTexture2D<UINT> probeOffsetTex = ResourceDescriptorHeap[g_ProbeOffsetIndexTexIndex];
    probeOffsetTex[id] = value;
}
UINT DDGI_Load_Probe_Offset_Index(UINT2 id)
{
    RWTexture2D<UINT> probeOffsetTex = ResourceDescriptorHeap[g_ProbeOffsetIndexTexIndex];
    return probeOffsetTex[id];
}

[numthreads(DDGI_PROBE_IRRADIANCE_NUM_TEXELS, DDGI_PROBE_IRRADIANCE_NUM_TEXELS, 1)]
void ClearScrolledProbes(uint3 id : SV_DispatchThreadID,
                         uint3 GroupThreadID : SV_GroupThreadID,
                         uint3 GroupID : SV_GroupID)
{
    const UINT probeIndex = GroupID.x + (GroupID.y * uint(g_GridDimensions.x));
    [branch]
    if (probeIndex >= PROBE_COUNT)
        return;

    uint cascadeIndex = 0;
    uint localProbeIndex = 0;
    DDGIDecodeProbeIndex(probeIndex, cascadeIndex, localProbeIndex);
    DDGICascadeData cascade = DDGILoadCascade(g_CascadeDataBufferIndex, cascadeIndex);

    int3 scrollOffsets = int3(round(cascade.ScrollOffsets.xyz));
    int3 scrollDelta = int3(round(cascade.ScrollDelta.xyz));
    [branch]
    if (!DDGIIsScrolledProbe(localProbeIndex, g_GridDimensions.xyz, scrollOffsets, scrollDelta))
        return;

    // Reset relocation offset and activate the recycled probe slot once per threadgroup.
    if (GroupThreadID.x == 0 && GroupThreadID.y == 0)
    {
        RWStructuredBuffer<float3> probeOffsetBuffer = ResourceDescriptorHeap[g_ProbeOffsetsIndex];
        probeOffsetBuffer[probeIndex] = float3(0.f, 0.f, 0.f);
        Elysia_DDGI_StoreProbeState(probeIndex, PROBE_STATE_ACTIVE);
    }

    // Clear 8x8 irradiance texels (1:1 with threadgroup) and 16x16 distance texels (2x2 per thread).
    RWTexture2D<float4> irrTex = ResourceDescriptorHeap[g_IrradianceTexIndex];
    irrTex[id.xy] = float4(0.f, 0.f, 0.f, 0.f);

    RWTexture2D<float2> distTex = ResourceDescriptorHeap[g_DistanceTexIndex];
    uint2 distBase = GroupID.xy * DDGI_PROBE_DEPTH_NUM_TEXELS + GroupThreadID.xy * 2;
    distTex[distBase + uint2(0, 0)] = float2(0.f, 0.f);
    distTex[distBase + uint2(1, 0)] = float2(0.f, 0.f);
    distTex[distBase + uint2(0, 1)] = float2(0.f, 0.f);
    distTex[distBase + uint2(1, 1)] = float2(0.f, 0.f);
}

[numthreads(64, 1, 1)]
void ResetProbeStates(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= PROBE_COUNT)
        return;
    Elysia_DDGI_StoreProbeState(id.x, PROBE_STATE_ACTIVE);
}

[numthreads(64, 1, 1)]
void UpdateProbeStates(uint3 id : SV_DispatchThreadID)
{
    uint probeIndex = id.x;
    [branch]
    if (probeIndex >= PROBE_COUNT)
        return;

    uint cascadeIndex = 0;
    uint localProbeIndex = 0;
    DDGIDecodeProbeIndex(probeIndex, cascadeIndex, localProbeIndex);
    DDGICascadeData cascade = DDGILoadCascade(g_CascadeDataBufferIndex, cascadeIndex);

    int3 scrollOffsets = int3(round(cascade.ScrollOffsets.xyz));
    int3 scrollDelta = int3(round(cascade.ScrollDelta.xyz));
    bool isScrolled = DDGIIsScrolledProbe(localProbeIndex, g_GridDimensions.xyz, scrollOffsets, scrollDelta);
    [branch]
    if (!isScrolled && (probeIndex % 4 != frameIndex % 4))
        return;

    // NVIDIA RTXGI-DDGI O(32) ray-based probe classification:
    // - >25% backfaces => stuck inside geometry => INACTIVE
    // - closest frontface within 1.5 cell diagonals => ACTIVE
    // - far in empty sky/underground void => INACTIVE
    int backfaceCount = 0;
    float closestFrontfaceDist = 1e27f;
    StructuredBuffer<GIData> GIDataBuffer = ResourceDescriptorHeap[g_GIDataBufferIndex];
    RWStructuredBuffer<UINT> probeStateBuffer = ResourceDescriptorHeap[g_ProbeStatesIndex];

    for (int rayIndex = 0; rayIndex < RELOCATE_RAY_COUNT; rayIndex ++)
    {
        float hitDist = GIDataBuffer[probeIndex * RAYS_PER_PROBE + rayIndex].Distance;
        if (hitDist < 0.f)
            backfaceCount ++;
        else
            closestFrontfaceDist = min(closestFrontfaceDist, hitDist);
    }

    if ((float)backfaceCount * rcp((float)RELOCATE_RAY_COUNT) > PROBE_BACKFACE_THRESHOLD)
    {
        probeStateBuffer[probeIndex] = PROBE_STATE_INACTIVE;
        return;
    }

    float maxActiveDistance = length(cascade.GridSpacing.xyz) * 1.5f;
    probeStateBuffer[probeIndex] = (closestFrontfaceDist <= maxActiveDistance)
                                       ? PROBE_STATE_ACTIVE
                                       : PROBE_STATE_INACTIVE;
}

[numthreads(64, 1, 1)]
void ClearProbeOffsetBuffer(uint3 id : SV_DispatchThreadID)
{
    uint probeIndex = id.x;
    if (probeIndex >= PROBE_COUNT)
        return;
    RWStructuredBuffer<float3> probeOffsetBuffer = ResourceDescriptorHeap[g_ProbeOffsetsIndex];
    probeOffsetBuffer[probeIndex] = 0.f;
}

[numthreads(64, 1, 1)]
void RelocateProbes(UINT3 id : SV_DispatchThreadID)
{
    UINT probeIndex = id.x;
    [branch]
    if (probeIndex >= PROBE_COUNT)
        return;

    uint cascadeIndex = 0;
    uint localProbeIndex = 0;
    DDGIDecodeProbeIndex(probeIndex, cascadeIndex, localProbeIndex);
    DDGICascadeData cascade = DDGILoadCascade(g_CascadeDataBufferIndex, cascadeIndex);

    int3 scrollOffsets = int3(round(cascade.ScrollOffsets.xyz));
    int3 scrollDelta = int3(round(cascade.ScrollDelta.xyz));
    bool isScrolled = DDGIIsScrolledProbe(localProbeIndex, g_GridDimensions.xyz, scrollOffsets, scrollDelta);
    [branch]
    if (!isScrolled && (probeIndex % 4 != frameIndex % 4))
        return;

    RWStructuredBuffer<float3> probeOffsetBuffer = ResourceDescriptorHeap[g_ProbeOffsetsIndex];
    StructuredBuffer<GIData> giDataBuffer = ResourceDescriptorHeap[g_GIDataBufferIndex];

    int closestBackfaceIndex = -1;
    int closestFrontfaceIndex = -1;
    int farthestFrontfaceIndex = -1;
    float backFaceCount = 0;
    float closestBackfaceDist = 1e27f;
    float closestFrontfaceDist = 1e27f;
    float farthestFrontfaceDist = 0.0f;

    for (UINT i = 0; i < RELOCATE_RAY_COUNT; ++i)
    {
        UINT rayIndex = probeIndex * RAYS_PER_PROBE + i;
        GIData giData = giDataBuffer[rayIndex];
        float hitDistance = giData.Distance;

        if (hitDistance < 0.f)
        {
            backFaceCount ++;
            hitDistance = (hitDistance) * -5.0f;
            if (hitDistance < closestBackfaceDist)
            {
                closestBackfaceIndex = i;
                closestBackfaceDist = hitDistance;
            }
        }
        else
        {
            if (hitDistance < closestFrontfaceDist)
            {
                closestFrontfaceDist = hitDistance;
                closestFrontfaceIndex = i;
            }
            if (hitDistance > farthestFrontfaceDist)
            {
                farthestFrontfaceDist = hitDistance;
                farthestFrontfaceIndex = i;
            }
        }
    }

    float3 spacing = max(cascade.GridSpacing.xyz, float3(0.25f, 0.25f, 0.25f));
    float minSpacing = min(spacing.x, min(spacing.y, spacing.z));
    float minFrontfaceDist = clamp(PROBE_MIN_FRONTFACE_DISTANCE * (minSpacing * 0.5f), 0.25f, 1.0f);

    float3 currentOffset = probeOffsetBuffer[probeIndex];
    float3 fullOffset = float3(1e27f, 1e27f, 1e27f);

    if (closestBackfaceIndex != -1 && (backFaceCount * rcp(RELOCATE_RAY_COUNT)) > PROBE_BACKFACE_THRESHOLD)
    {
        float3 backfaceDir = DDGIGetProbeRayDir(closestBackfaceIndex, RAYS_PER_PROBE, g_RandomRotation);
        fullOffset = currentOffset + (backfaceDir * (closestBackfaceDist + minFrontfaceDist * 0.5f));
    }
    else if (closestFrontfaceDist < minFrontfaceDist && closestFrontfaceIndex != -1 && farthestFrontfaceIndex != -1)
    {
        float3 closeDir = DDGIGetProbeRayDir(closestFrontfaceIndex, RAYS_PER_PROBE, g_RandomRotation);
        float3 farDir = DDGIGetProbeRayDir(farthestFrontfaceIndex, RAYS_PER_PROBE, g_RandomRotation);
        if (dot(closeDir, farDir) <= 0.f)
        {
            farDir *= min(farthestFrontfaceDist, minSpacing * 0.45f);
            fullOffset = currentOffset + farDir;
        }
    }
    else if (closestFrontfaceDist > minFrontfaceDist)
    {
        float offsetLen = length(currentOffset);
        if (offsetLen > 1e-5f)
        {
            float moveBackMargin = min(closestFrontfaceDist - minFrontfaceDist, offsetLen);
            float3 moveBackDirection = -currentOffset * rcp(offsetLen);
            fullOffset = currentOffset + (moveBackMargin * moveBackDirection);
        }
    }

    float3 normalizedOffset = fullOffset / spacing;
    if (dot(normalizedOffset, normalizedOffset) < 0.2025f) // 0.45 * 0.45 == 0.2025
    {
        probeOffsetBuffer[probeIndex] = fullOffset;
    }
}

[numthreads(DDGI_PROBE_IRRADIANCE_NUM_TEXELS, DDGI_PROBE_IRRADIANCE_NUM_TEXELS, 1)]
void ProbeIrradianceBlending(uint3 id : SV_DispatchThreadID,
                             uint3 GroupThreadID : SV_GroupThreadID,
                             uint3 GroupID : SV_GroupID)
{
    const UINT N = DDGI_PROBE_IRRADIANCE_NUM_TEXELS;
    const UINT numThreads = N * N;
    const uint localIdx = GroupThreadID.y * N + GroupThreadID.x;
    const UINT probeIndex = GroupID.x + (GroupID.y * uint(g_GridDimensions.x));

    [branch]
    if (probeIndex >= PROBE_COUNT)
        return;

    uint cascadeIndex = 0;
    uint localProbeIndex = 0;
    DDGIDecodeProbeIndex(probeIndex, cascadeIndex, localProbeIndex);
    DDGICascadeData cascade = DDGILoadCascade(g_CascadeDataBufferIndex, cascadeIndex);

    int3 scrollOffsets = int3(round(cascade.ScrollOffsets.xyz));
    int3 scrollDelta = int3(round(cascade.ScrollDelta.xyz));
    bool isScrolled = DDGIIsScrolledProbe(localProbeIndex, g_GridDimensions.xyz, scrollOffsets, scrollDelta);

    // Only blend probes traced on this frame (avoids scrambling directions with new g_RandomRotation).
    [branch]
    if (!isScrolled && (probeIndex % 4 != frameIndex % 4))
        return;

    const UINT currProbeState = Elysia_DDGI_LoadeProbeState(probeIndex);
    // Uniform threadgroup early-out BEFORE GroupMemoryBarrier / AllMemoryBarrier (no divergence deadlock).
    [branch]
    if (!isScrolled && currProbeState == PROBE_STATE_INACTIVE)
        return;

    StructuredBuffer<GIData> GIDataBuffer = ResourceDescriptorHeap[g_GIDataBufferIndex];
    for (UINT i = localIdx; i < RAYS_PER_PROBE; i += numThreads)
    {
        UINT rayIndex = probeIndex * RAYS_PER_PROBE + i;
        GIData giData = GIDataBuffer[rayIndex];
        g_RayRadiance[i] = giData.Irradiance;
        g_RayDistance[i] = giData.Distance;
        g_RayDirection[i] = DDGIGetProbeRayDir(i, RAYS_PER_PROBE, g_RandomRotation);
    }

    GroupMemoryBarrierWithGroupSync();

    bool isBorder = (GroupThreadID.x == 0 || GroupThreadID.x == (N - 1) ||
                     GroupThreadID.y == 0 || GroupThreadID.y == (N - 1));
    [branch]
    if (!isBorder)
    {
        float2 uv = (float2(GroupThreadID.xy) - 1.f + 0.5f) * rcp((float)(N - 2));
        float2 octUV = uv * 2.0f - 1.0f;
        float3 probeDirection = OctDecode(octUV);

        float probeRandomRayBackfaceThreshold = 0.1f;
        uint backfaces = 0;
        uint maxBackfaces = uint((RAYS_PER_PROBE - RELOCATE_RAY_COUNT) * probeRandomRayBackfaceThreshold);
        bool tooManyBackfaces = false;
        float4 accumulatedIrradiance = 0.0f;
        for (int rayIndex = RELOCATE_RAY_COUNT; rayIndex < RAYS_PER_PROBE; rayIndex ++)
        {
            float3 rayDir = g_RayDirection[rayIndex];
            float rayDistance = g_RayDistance[rayIndex];

            // Backface hit, don't blend
            [branch]
            if (rayDistance < 0.0f)
            {
                backfaces ++;
                if (backfaces >= maxBackfaces)
                {
                    tooManyBackfaces = true;
                    break;
                }
                continue;
            }

            float3 rayRadiance = g_RayRadiance[rayIndex];
            float weight = max(0.f, dot(probeDirection, rayDir));
            accumulatedIrradiance += float4(rayRadiance * weight, weight);
        }

        if (!tooManyBackfaces)
        {
            float epsilon = float(RAYS_PER_PROBE - RELOCATE_RAY_COUNT) * 1e-9f;
            float hysteresis = saturate(g_DDGIBlendWeight);

            float3 netIrradiance = accumulatedIrradiance.rgb / (2.0f * max(accumulatedIrradiance.a, epsilon));
            float4 historyIrradiance = Elysia_DDGI_LoadIrradiance(id.xy);

            if (isScrolled || dot(historyIrradiance.rgb, historyIrradiance.rgb) == 0)
            {
                hysteresis = 0.0f;
            }

            netIrradiance = pow(max(netIrradiance, 0.0f), 1.0f / g_DDGIEncodingGamma);
            float3 delta = netIrradiance - historyIrradiance.rgb;

            if (!isScrolled && DDGIMaxComponent(historyIrradiance.rgb - netIrradiance) > g_ProbeIrradianceThreshold)
            {
                hysteresis = max(0, hysteresis - 0.75f);
            }
            float luminanceDelta = DDGILinearRGBToLuminance(delta);
            if (!isScrolled && luminanceDelta > g_ProbeBrightnessThreshold)
            {
                delta *= 0.25f;
            }

            static const float c_threshold = 1.f / 1024.f;
            float3 lerpDelta = (1.f - hysteresis) * delta;
            if (!isScrolled && DDGIMaxComponent(netIrradiance) < DDGIMaxComponent(historyIrradiance.rgb))
            {
                lerpDelta = min(max(c_threshold, abs(lerpDelta)), abs(delta)) * sign(lerpDelta);
            }

            float3 finalColor = isScrolled ? netIrradiance : (historyIrradiance.rgb + lerpDelta);
            Elysia_DDGI_StoreIrradiance(id.xy, finalColor);
        }
    }

    AllMemoryBarrierWithGroupSync();

    [branch]
    if (isBorder)
    {
        uint2 localCoord = GroupThreadID.xy;
        uint2 copyLocalCoord;

        bool isCorner = ((localCoord.x == 0 || localCoord.x == N - 1) &&
                         (localCoord.y == 0 || localCoord.y == N - 1));

        if (isCorner)
        {
            copyLocalCoord.x = (localCoord.x == 0) ? N - 2 : 1;
            copyLocalCoord.y = (localCoord.y == 0) ? N - 2 : 1;
        }
        else if (localCoord.x == 0 || localCoord.x == (N - 1))
        {
            copyLocalCoord.x = (localCoord.x == 0) ? N - 2 : 1;
            copyLocalCoord.y = (N - 1) - localCoord.y;
        }
        else
        {
            copyLocalCoord.y = (localCoord.y == 0) ? N - 2 : 1;
            copyLocalCoord.x = (N - 1) - localCoord.x;
        }

        uint2 globalCopyPos = GroupID.xy * N + copyLocalCoord;
        float3 borderIrr = Elysia_DDGI_LoadIrradiance(globalCopyPos).rgb;
        Elysia_DDGI_StoreIrradiance(id.xy, borderIrr);
    }
}

[numthreads(DDGI_PROBE_DEPTH_NUM_TEXELS, DDGI_PROBE_DEPTH_NUM_TEXELS, 1)]
void ProbeDepthBlending(uint3 id : SV_DispatchThreadID,
                        uint3 GroupThreadID : SV_GroupThreadID,
                        uint3 GroupID : SV_GroupID)
{
    const UINT N = DDGI_PROBE_DEPTH_NUM_TEXELS;
    const UINT numThreads = N * N;
    const uint localIdx = GroupThreadID.y * N + GroupThreadID.x;
    const UINT probeIndex = GroupID.x + (GroupID.y * uint(g_GridDimensions.x));

    [branch]
    if (probeIndex >= PROBE_COUNT)
        return;

    uint cascadeIndex = 0;
    uint localProbeIndex = 0;
    DDGIDecodeProbeIndex(probeIndex, cascadeIndex, localProbeIndex);
    DDGICascadeData cascade = DDGILoadCascade(g_CascadeDataBufferIndex, cascadeIndex);

    int3 scrollOffsets = int3(round(cascade.ScrollOffsets.xyz));
    int3 scrollDelta = int3(round(cascade.ScrollDelta.xyz));
    bool isScrolled = DDGIIsScrolledProbe(localProbeIndex, g_GridDimensions.xyz, scrollOffsets, scrollDelta);

    [branch]
    if (!isScrolled && (probeIndex % 4 != frameIndex % 4))
        return;

    const UINT currProbeState = Elysia_DDGI_LoadeProbeState(probeIndex);
    [branch]
    if (!isScrolled && currProbeState == PROBE_STATE_INACTIVE)
        return;

    StructuredBuffer<GIData> GIDataBuffer = ResourceDescriptorHeap[g_GIDataBufferIndex];
    for (UINT i = localIdx; i < RAYS_PER_PROBE; i += numThreads)
    {
        GIData giData = GIDataBuffer[probeIndex * RAYS_PER_PROBE + i];
        g_RayDistance[i] = giData.Distance;
        g_RayDirection[i] = DDGIGetProbeRayDir(i, RAYS_PER_PROBE, g_RandomRotation);
    }

    GroupMemoryBarrierWithGroupSync();

    bool isBorder = (GroupThreadID.x == 0 || GroupThreadID.x == (N - 1) ||
                     GroupThreadID.y == 0 || GroupThreadID.y == (N - 1));
    [branch]
    if (!isBorder)
    {
        float2 uv = (float2(GroupThreadID.xy) - 1.f + 0.5f) / (float)(N - 2);
        float2 octUV = uv * 2.0f - 1.0f;
        float3 probeDirection = OctDecode(octUV);

        float2 accumulatedDist = 0.0f;
        float distSumWeight = 0.f;
        float probeMaxRayDistance = length(cascade.GridSpacing.xyz) * 1.5f;
        for (int rayIndex = RELOCATE_RAY_COUNT; rayIndex < RAYS_PER_PROBE; rayIndex ++)
        {
            float3 rayDir = g_RayDirection[rayIndex];
            float rayDistance = g_RayDistance[rayIndex];

            float weight = max(0.f, dot(probeDirection, rayDir));
            float distWeight = pow(weight, 50);
            float absDist = min(abs(rayDistance), probeMaxRayDistance);
            accumulatedDist += float2(absDist * distWeight, (absDist * absDist) * distWeight);
            distSumWeight += distWeight;
        }
        float epsilon = float(RAYS_PER_PROBE - RELOCATE_RAY_COUNT) * 1e-9f;
        float distHysteresis = saturate(g_DDGIBlendWeight);
        float2 historyDist = Elysia_DDGI_LoadDist(id.xy);

        float2 netDist = accumulatedDist / (2.f * max(distSumWeight, epsilon));

        if (isScrolled || dot(historyDist, historyDist) == 0)
        {
            distHysteresis = 0.0f;
        }

        float2 finalDist = lerp(netDist, historyDist, distHysteresis);
        Elysia_DDGI_StoreDist(id.xy, finalDist);
    }

    AllMemoryBarrierWithGroupSync();

    [branch]
    if (isBorder)
    {
        uint2 localCoord = GroupThreadID.xy;
        uint2 copyLocalCoord;

        // 2. 计算八面体映射的镜像拷贝坐标
        // 处理四个角 (Corners)：对角线镜像
        bool isCorner = ((localCoord.x == 0 || localCoord.x == N - 1) &&
                         (localCoord.y == 0 || localCoord.y == N - 1));

        if (isCorner)
        {
            // 角像素拷贝自其对角线上最远的内部像素
            copyLocalCoord.x = (localCoord.x == 0) ? N - 2 : 1;
            copyLocalCoord.y = (localCoord.y == 0) ? N - 2 : 1;
        }
        else if (localCoord.x == 0 || localCoord.x == (N - 1))
        {
            // 左右边界：纵向镜像拷贝
            copyLocalCoord.x = (localCoord.x == 0) ? N - 2 : 1;
            copyLocalCoord.y = (N - 1) - localCoord.y;
        }
        else // 上下边界 (localCoord.y == 0 || localCoord.y == N - 1)
        {
            // 上下边界：横向镜像拷贝
            copyLocalCoord.y = (localCoord.y == 0) ? N - 2 : 1;
            copyLocalCoord.x = (N - 1) - localCoord.x;
        }

        // 3. 计算全局采样坐标并写入
        uint2 globalCopyPos = GroupID.xy * N + copyLocalCoord;

        // 同时缝合 Irradiance 和 Distance
        float2 borderDist = Elysia_DDGI_LoadDist(globalCopyPos).rg;

        Elysia_DDGI_StoreDist(id.xy, borderDist);
    }
}