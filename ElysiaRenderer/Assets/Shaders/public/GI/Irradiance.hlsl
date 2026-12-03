#ifndef RTXGI_DDGI_IRRADIANCE_HLSL
#define RTXGI_DDGI_IRRADIANCE_HLSL

#include "private\ShadingCommon.hlsl"

#define MIN_DISTANCE_BETWEEN_PROBES 1.f

// 计算世界空间点对应的网格坐标
float3 GetGridCoord(float3 positionWS,
                    float3 gridOrigin,
                    float3 gridSpacing)
{
    return (positionWS - gridOrigin) / gridSpacing;
}

/**
 * Computes the surfaceBias parameter used by DDGIGetVolumeIrradiance().
 * The surfaceNormal and cameraDirection arguments are expected to be normalized.
 */
float3 DDGIGetSurfaceBias(float3 surfaceNormal,
                          float3 cameraDirection,
                          float3 probeNormalBias,
                          float3 probeViewBias)
{
    float3 o = (surfaceNormal * probeNormalBias) + (-cameraDirection * probeViewBias);
    // o *= 0.3f * (0.75f * MIN_DISTANCE_BETWEEN_PROBES);
    return o;
}

// 单级联 DDGI 采样（支持环形滚动 + 级联切片索引 + 有效权重输出）
float3 SampleDDGIWithValidity(float3 positionWS,
                              float3 normalWS,
                              float3 surfaceBias,
                              float3 gridOrigin,
                              float3 gridSpacing,
                              float3 gridDimensions,
                              float gamma,
                              float4 irradianceTexSize,
                              UINT irradianceTexIndex,
                              float4 distanceTexSize,
                              UINT distanceTexIndex,
                              UINT probeOffsetsBufferIndex,
                              UINT ProbeStatesIndex,
                              UINT samplerIndex,
                              int3 probeScrollOffsets,
                              uint cascadeIndex,
                              out bool hasValidSample)
{
    hasValidSample = false;
    float3 biasPositionWS = positionWS + surfaceBias;
    float3 gridMax = gridOrigin + (gridDimensions - 1.0f) * gridSpacing;
    float3 clampedBiasPos = clamp(biasPositionWS, gridOrigin, gridMax);

    float3 gridCoord = GetGridCoord(clampedBiasPos, gridOrigin, gridSpacing);
    int3 baseProbeCoords = int3(floor(gridCoord));
    float3 alpha = saturate(gridCoord - float3(baseProbeCoords));

    float3 sumIrradiance = 0.f;
    float sumWeight = 0.f;
    StructuredBuffer<float3> probeOffsetsBuffer = ResourceDescriptorHeap[probeOffsetsBufferIndex];
    StructuredBuffer<UINT> probeStates = ResourceDescriptorHeap[ProbeStatesIndex];

    int3 dims = int3(gridDimensions);
    uint cascadeProbeBase = cascadeIndex * DDGI_PROBES_PER_CASCADE;
    int cascadeRowBase = int(cascadeIndex) * dims.y * dims.z;

    [unroll(8)]
    for (int i = 0; i < 8; ++i)
    {
        // 获取相邻探针的逻辑网格坐标 [0, dims-1]
        int3 offset = int3(i, i >> 1, i >> 2) & int3(1, 1, 1);
        int3 logicalCoords = clamp(baseProbeCoords + offset, int3(0, 0, 0), dims - int3(1, 1, 1));

        // 通过环形滚动偏移映射到物理存储槽位与 Atlas 坐标
        int3 storageCoords = DDGIGetScrollingStorageCoord(logicalCoords, gridDimensions, probeScrollOffsets);
        uint adjProbeIdx = cascadeProbeBase +
                           uint(storageCoords.x + storageCoords.y * dims.x + storageCoords.z * (dims.x * dims.y));

        UINT probeState = probeStates[adjProbeIdx];
        if (probeState == PROBE_STATE_INACTIVE)
            continue;

        float3 posOffset = probeOffsetsBuffer[adjProbeIdx];
        // 世界坐标使用逻辑坐标，历史缓存与偏移使用物理槽位
        float3 adjProbeWorldPos = gridOrigin + float3(logicalCoords) * gridSpacing + posOffset;

        // 点到探针的方向与距离
        float3 positionWSToAdjProbe = normalize(adjProbeWorldPos - positionWS);
        float3 biasPositionWSToAdjProbe = normalize(adjProbeWorldPos - biasPositionWS);
        float biasPositionWSToAdjProbeDist = length(adjProbeWorldPos - biasPositionWS);

        // 三线性插值权重
        float3 trilinear = max(0.001f, lerp(1.0 - alpha, alpha, (float3)offset));
        float trilinearWeight = trilinear.x * trilinear.y * trilinear.z;
        float weight = 1.f;

        // 方向性权重 (Wrap Shading)
        float wrapShading = (dot(positionWSToAdjProbe, normalWS) + 1.f) * 0.5f;
        weight *= (wrapShading * wrapShading) + 0.2f;

        // 计算当前探针在物理图集中的采样 UV
        float2 octantCoords = OctEncode(-biasPositionWSToAdjProbe);
        uint2 atlasPos = uint2(storageCoords.x, uint(cascadeRowBase + storageCoords.y + storageCoords.z * dims.y));
        float2 uv = (octantCoords * 0.5f + 0.5f) * (DDGI_PROBE_DEPTH_NUM_TEXELS - 2.f) + 1.0f;
        float2 finalUV = (float2(atlasPos * DDGI_PROBE_DEPTH_NUM_TEXELS) + uv) * distanceTexSize.zw;

        // 采样平均距离 (R) 和距离平方 (G)
        float2 moments = SampleTexture2D_LOD(distanceTexIndex, finalUV, samplerIndex, 0).rg * 2.f;
        float mean = moments.x;
        float mean2 = moments.y;
        float chebyshevWeight = 1.0f;
        if (biasPositionWSToAdjProbeDist > mean)
        {
            float variance = abs(Pow2(mean) - mean2);
            chebyshevWeight = variance / (variance + Pow2(biasPositionWSToAdjProbeDist - mean) + 1e-6f);
            chebyshevWeight = max(Pow3(chebyshevWeight), 0.0f);
        }
        weight *= max(0.05f, chebyshevWeight);
        weight = max(1e-6f, weight);

        const float crushThreshold = 0.2f;
        if (weight < crushThreshold)
        {
            weight *= (weight * weight) * (1.f / (crushThreshold * crushThreshold));
        }
        weight *= trilinearWeight;

        float2 octantCoordsIrr = OctEncode(normalWS);
        uv = (octantCoordsIrr * 0.5f + 0.5f) * (DDGI_PROBE_IRRADIANCE_NUM_TEXELS - 2.f) + 1.0f;
        finalUV = (float2(atlasPos * DDGI_PROBE_IRRADIANCE_NUM_TEXELS) + uv) * irradianceTexSize.zw;
        float3 probeColor = SampleTexture2D_LOD(irradianceTexIndex, finalUV, samplerIndex, 0).rgb;

        float3 exponent = gamma * 0.5f;
        probeColor = pow(max(probeColor, 0.0f), exponent);

        sumIrradiance += probeColor * weight;
        sumWeight += weight;
    }

    if (sumWeight <= 0.f)
        return 0.f;

    hasValidSample = true;
    float3 finalIrradiance = sumIrradiance / sumWeight;
    finalIrradiance *= finalIrradiance;
    finalIrradiance *= TWO_PI;
    return finalIrradiance;
}

// 兼容单级联调用入口
float3 SampleDDGI(float3 positionWS,
                  float3 normalWS,
                  float3 surfaceBias,
                  float3 gridOrigin,
                  float3 gridSpacing,
                  float3 gridDimensions,
                  float gamma,
                  float4 irradianceTexSize,
                  UINT irradianceTexIndex,
                  float4 distanceTexSize,
                  UINT distanceTexIndex,
                  UINT probeOffsetsBufferIndex,
                  UINT ProbeStatesIndex,
                  UINT samplerIndex,
                  int3 probeScrollOffsets = int3(0, 0, 0),
                  uint cascadeIndex = 0)
{
    bool valid = false;
    return SampleDDGIWithValidity(positionWS,
                                  normalWS,
                                  surfaceBias,
                                  gridOrigin,
                                  gridSpacing,
                                  gridDimensions,
                                  gamma,
                                  irradianceTexSize,
                                  irradianceTexIndex,
                                  distanceTexSize,
                                  distanceTexIndex,
                                  probeOffsetsBufferIndex,
                                  ProbeStatesIndex,
                                  samplerIndex,
                                  probeScrollOffsets,
                                  cascadeIndex,
                                  valid);
}

// 双级联 DDGI 采样：Near (Cascade 0) -> Far (Cascade 1) -> 极远景 Sky SH 平滑无缝过渡
float3 SampleDDGICascades(float3 positionWS,
                          float3 normalWS,
                          float3 viewDirWS,
                          float probeNormalBias,
                          float probeViewBias,
                          float3 gridDimensions,
                          float gamma,
                          float4 irradianceTexSize,
                          UINT irradianceTexIndex,
                          float4 distanceTexSize,
                          UINT distanceTexIndex,
                          UINT probeOffsetsBufferIndex,
                          UINT probeStatesIndex,
                          UINT cascadeDataBufferIndex,
                          UINT samplerIndex,
                          float3 fallbackIrradiance)
{
    DDGICascadeData c0 = DDGILoadCascade(cascadeDataBufferIndex, 0);
    DDGICascadeData c1 = DDGILoadCascade(cascadeDataBufferIndex, 1);

    float3 bias0 = DDGIGetSurfaceBias(normalWS, viewDirWS, probeNormalBias, probeViewBias);
    float w0 = DDGIGetVolumeBlendWeight(positionWS, c0.GridOrigin.xyz, c0.GridSpacing.xyz, gridDimensions);

    float3 nearGI = 0.0f;
    bool nearValid = false;
    if (w0 > 0.0f)
    {
        nearGI = SampleDDGIWithValidity(positionWS,
                                        normalWS,
                                        bias0,
                                        c0.GridOrigin.xyz,
                                        c0.GridSpacing.xyz,
                                        gridDimensions,
                                        gamma,
                                        irradianceTexSize,
                                        irradianceTexIndex,
                                        distanceTexSize,
                                        distanceTexIndex,
                                        probeOffsetsBufferIndex,
                                        probeStatesIndex,
                                        samplerIndex,
                                        int3(round(c0.ScrollOffsets.xyz)),
                                        0,
                                        nearValid);
    }

    float effectiveW0 = nearValid ? w0 : 0.0f;
    if (effectiveW0 >= 1.0f)
        return nearGI;

    // Far cascade uses spacing-scaled surface bias to avoid self-shadowing on coarser grids.
    float3 spacingRatio = c1.GridSpacing.xyz / max(c0.GridSpacing.xyz, float3(0.25f, 0.25f, 0.25f));
    float biasScale = clamp(max(spacingRatio.x, max(spacingRatio.y, spacingRatio.z)), 1.0f, 4.0f);
    float3 bias1 = bias0 * biasScale;
    float w1 = DDGIGetVolumeBlendWeight(positionWS, c1.GridOrigin.xyz, c1.GridSpacing.xyz, gridDimensions);

    float3 farGI = 0.0f;
    bool farValid = false;
    if (w1 > 0.0f)
    {
        farGI = SampleDDGIWithValidity(positionWS,
                                       normalWS,
                                       bias1,
                                       c1.GridOrigin.xyz,
                                       c1.GridSpacing.xyz,
                                       gridDimensions,
                                       gamma,
                                       irradianceTexSize,
                                       irradianceTexIndex,
                                       distanceTexSize,
                                       distanceTexIndex,
                                       probeOffsetsBufferIndex,
                                       probeStatesIndex,
                                       samplerIndex,
                                       int3(round(c1.ScrollOffsets.xyz)),
                                       1,
                                       farValid);
    }

    float effectiveW1 = farValid ? w1 : 0.0f;
    float3 outerGI = lerp(fallbackIrradiance, farGI, effectiveW1);
    return lerp(outerGI, nearGI, effectiveW0);
}

// closesthit 调用（支持 RTXGI 环形滚动偏移 probeScrollOffsets）
float3 SampleDDGI(float3 positionWS,
                  float3 normalWS,
                  float3 surfaceBias,
                  float3 gridOrigin,
                  float3 gridSpacing,
                  float3 gridDimensions,
                  float gamma,
                  float4 irradianceTexSize,
                  UINT irradianceTexIndex,
                  float4 distanceTexSize,
                  UINT distanceTexIndex,
                  StructuredBuffer<float3> ProbeOffsets,
                  StructuredBuffer<UINT> ProbeStates,
                  SamplerState linearClampSampler,
                  int3 probeScrollOffsets = int3(0, 0, 0))
{
    float3 biasPositionWS = positionWS + surfaceBias;
    float3 gridMax = gridOrigin + (gridDimensions - 1.0f) * gridSpacing;
    float3 clampedBiasPos = clamp(biasPositionWS, gridOrigin, gridMax);

    float3 gridCoord = GetGridCoord(clampedBiasPos, gridOrigin, gridSpacing);
    int3 baseProbeCoords = int3(floor(gridCoord));
    float3 alpha = saturate(gridCoord - float3(baseProbeCoords));

    float3 sumIrradiance = 0.f;
    float sumWeight = 0.f;

    int3 dims = int3(gridDimensions);
    [unroll(8)]
    for (int i = 0; i < 8; ++i)
    {
        int3 offset = int3(i, i >> 1, i >> 2) & int3(1, 1, 1);
        int3 logicalCoords = clamp(baseProbeCoords + offset, int3(0, 0, 0), dims - int3(1, 1, 1));

        int3 storageCoords = DDGIGetScrollingStorageCoord(logicalCoords, gridDimensions, probeScrollOffsets);
        uint adjProbeIdx = uint(storageCoords.x + storageCoords.y * dims.x + storageCoords.z * (dims.x * dims.y));

        UINT probeState = ProbeStates[adjProbeIdx];
        if (probeState == PROBE_STATE_INACTIVE)
            continue;

        float3 posOffset = ProbeOffsets[adjProbeIdx];
        float3 adjProbeWorldPos = gridOrigin + float3(logicalCoords) * gridSpacing + posOffset;

        float3 positionWSToAdjProbe = normalize(adjProbeWorldPos - positionWS);
        float3 biasPositionWSToAdjProbe = normalize(adjProbeWorldPos - biasPositionWS);
        float biasPositionWSToAdjProbeDist = length(adjProbeWorldPos - biasPositionWS);

        float3 trilinear = max(0.001f, lerp(1.0 - alpha, alpha, (float3)offset));
        float trilinearWeight = trilinear.x * trilinear.y * trilinear.z;
        float weight = 1.f;

        float wrapShading = (dot(positionWSToAdjProbe, normalWS) + 1.f) * 0.5f;
        weight *= (wrapShading * wrapShading) + 0.2f;

        float2 octantCoords = OctEncode(-biasPositionWSToAdjProbe);
        uint2 atlasPos = uint2(storageCoords.x, storageCoords.y + storageCoords.z * dims.y);
        float2 uv = (octantCoords * 0.5f + 0.5f) * (DDGI_PROBE_DEPTH_NUM_TEXELS - 2.f) + 1.0f;
        float2 finalUV = (float2(atlasPos * DDGI_PROBE_DEPTH_NUM_TEXELS) + uv) * distanceTexSize.zw;

        float2 moments = SampleTexture2D(distanceTexIndex, finalUV, linearClampSampler).rg * 2.f;
        float mean = moments.x;
        float mean2 = moments.y;
        float chebyshevWeight = 1.0f;
        if (biasPositionWSToAdjProbeDist > mean)
        {
            float variance = abs(Pow2(mean) - mean2);
            chebyshevWeight = variance / (variance + Pow2(biasPositionWSToAdjProbeDist - mean) + 1e-6f);
            chebyshevWeight = max(Pow3(chebyshevWeight), 0.0f);
        }
        weight *= max(0.05f, chebyshevWeight);
        weight = max(1e-6f, weight);

        const float crushThreshold = 0.2f;
        if (weight < crushThreshold)
        {
            weight *= (weight * weight) * (1.f / (crushThreshold * crushThreshold));
        }
        weight *= trilinearWeight;

        float2 octantCoordsIrr = OctEncode(normalWS);
        uv = (octantCoordsIrr * 0.5f + 0.5f) * (DDGI_PROBE_IRRADIANCE_NUM_TEXELS - 2.f) + 1.0f;
        finalUV = (float2(atlasPos * DDGI_PROBE_IRRADIANCE_NUM_TEXELS) + uv) * irradianceTexSize.zw;
        float3 probeColor = SampleTexture2D(irradianceTexIndex, finalUV, linearClampSampler).rgb;
        probeColor = pow(probeColor, gamma * 0.5f);

        sumIrradiance += probeColor * weight;
        sumWeight += weight;
    }

    if (sumWeight <= 0.f)
        return 0.f;

    float3 finalIrradiance = sumIrradiance / sumWeight;
    finalIrradiance *= finalIrradiance;
    finalIrradiance *= TWO_PI;
    return finalIrradiance;
}

#endif