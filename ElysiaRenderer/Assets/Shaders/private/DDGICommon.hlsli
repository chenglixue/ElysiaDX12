#ifndef DDGI_COMMON_H
#define DDGI_COMMON_H
#include "ShadingCommon.hlsl"
#include "private/Random.hlsl"

#define DDGI_CASCADE_COUNT 2
#define DDGI_PROBES_PER_CASCADE 5760   // 24 * 10 * 24 per cascade
#define PROBE_COUNT (DDGI_PROBES_PER_CASCADE * DDGI_CASCADE_COUNT) // 11520 total
#define RAYS_PER_PROBE 128
#define DDGI_PROBE_IRRADIANCE_NUM_TEXELS 8
#define DDGI_PROBE_DEPTH_NUM_TEXELS 16
#define DXR_MAX 10000
#define DXR_SHADOW_MAX 1e27f
#define DXR_MISS_DIST 1e27f

#define PROBE_STATE_INACTIVE 0
#define PROBE_STATE_ACTIVE   1
#define RELOCATE_RAY_COUNT 32

# define NEAR_GI_DISTANCE 5
# define MIDDLE_GI_DISTANCE 10
# define FAR_GI_DISTANCE 15

struct Vertex
{
    float3 positionOS;
    float2 uv;
    float3 normalOS;
    float4 tangentOS;
};

struct RayData
{
    Vector3 Position;
    float hitDist;
    Vector3 Albedo;
    UINT hitKind;
    Vector4 Normal;
    Vector4 ShadingNormal;
};
struct CompactedRay
{
    Vector4 Position;
    Vector4 Data;
};
struct GIData
{
    Vector3 Irradiance;
    float Distance;
};

struct ShadowRayload
{
    bool isHit;
};

struct InstanceData
{
    UINT BaseColorTexIndex;
    UINT NormalTexIndex;
    UINT MetallicTexIndex;
    UINT RoughnessTexIndex;

    UINT VertexOffset;
    UINT IndexOffset;
    UINT VertexBufferIndex;
    UINT IndexBufferIndex;

    float4 BaseColor;
};

struct AABBData
{
    Vector3 Min;
    float pad0;
    Vector3 Max;
    float pad1;
};

struct DDGICascadeData
{
    float4 GridOrigin;    // xyz = world-space min corner of logical cell (0,0,0)
    float4 GridSpacing;   // xyz = probe spacing in meters
    float4 ScrollOffsets; // xyz = cumulative integer scroll steps
    float4 ScrollDelta;   // xyz = this frame's integer scroll delta
};

struct Reservoir
{
    Vector3 direction;
    float weightSum;
    Vector3 hitPos;
    float numSamples;

    float hitDistance;
    float estimatorWeight;
    uint packedNormal;
};

Vertex InterpolateVertex(Vertex vertices[3], float3 barycentrics)
{
    Vertex o = (Vertex)0;

    for (UINT i = 0; i < 3; i ++)
    {
        o.positionOS += barycentrics[i] * vertices[i].positionOS;
        o.normalOS += barycentrics[i] * vertices[i].normalOS;
        o.tangentOS.xyz += barycentrics[i] * vertices[i].tangentOS.xyz;
        o.uv += barycentrics[i] * vertices[i].uv;
    }

    o.normalOS = normalize(o.normalOS);
    o.tangentOS.xyz = normalize(o.tangentOS.xyz);
    o.tangentOS.w = vertices[0].tangentOS.w;

    return o;
}

bool IsPointInAABB(float3 position, AABBData aabb, float margin)
{
    // 将包围盒向外扩充一个 margin (通常是探针间距)
    return (position.x >= aabb.Min.x - margin && position.x <= aabb.Max.x + margin) &&
           (position.y >= aabb.Min.y - margin && position.y <= aabb.Max.y + margin) &&
           (position.z >= aabb.Min.z - margin && position.z <= aabb.Max.z + margin);
}

float2 SignNotZero(float2 v)
{
    return float2((v.x >= 0.0) ? +1.0 : -1.0, (v.y >= 0.0) ? +1.0 : -1.0);
}

// 3D dir normalize to [-1, 1]
float2 OctEncode(float3 n)
{
    n *= rcp((abs(n.x) + abs(n.y) + abs(n.z)));
    float2 result = n.xy;
    if (n.z < 0.0)
    {
        result = (1.0 - abs(result.yx)) * SignNotZero(result);
    }
    return result;
}

// [-1, 1] to normalized 3D dir
float3 OctDecode(float2 f)
{
    float3 n = float3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.xy += (n.xy >= 0.0) ? -t : t;
    return normalize(n);
}

uint PCG_Hash(uint input)
{
    uint state = input * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float RandomFloat(uint p, uint r, uint f)
{
    uint seed = PCG_Hash(p ^ PCG_Hash(r ^ PCG_Hash(f)));

    return (float)(seed & 0x00FFFFFF) / (float)0x01000000;
}

float2 GetProbeUV(uint probeIndex, float2 octUV, float3 gridDims, float probeRes)
{
    // 1. 将 [-1, 1] 映射到 [0, 1]
    float2 normalizedOctUV = octUV * 0.5 + 0.5;

    // 2. 找到探针在 Atlas 中的 2D 索引 
    uint probeX = probeIndex % (uint)gridDims.x;
    uint probeY = probeIndex * rcp((uint)gridDims.x);

    // 3. 计算该探针 8x8 块的左上角像素坐标 (带 1 像素边框偏移)
    float2 probeTopLeft = float2(probeX, probeY) * (probeRes + 2.0) + 1.0;

    // 4. 将局部 [0, 1] 映射到该块的像素范围内
    float2 pixelPos = probeTopLeft + normalizedOctUV * probeRes;

    // 5. 转换到全局 UV 空间
    float2 atlasSize = float2(gridDims.x, gridDims.y * gridDims.z) * (probeRes + 2.0);
    return pixelPos * rcp(atlasSize);
}

int3 DDGIPositiveMod(int3 value, int3 modulus)
{
    return ((value % modulus) + modulus) % modulus;
}

void DDGIDecodeProbeIndex(uint globalProbeIndex, out uint cascadeIndex, out uint localProbeIndex)
{
    cascadeIndex = globalProbeIndex / DDGI_PROBES_PER_CASCADE;
    localProbeIndex = globalProbeIndex % DDGI_PROBES_PER_CASCADE;
}

DDGICascadeData DDGILoadCascade(UINT cascadeDataBufferIndex, uint cascadeIndex)
{
    StructuredBuffer<DDGICascadeData> cascades = ResourceDescriptorHeap[cascadeDataBufferIndex];
    return cascades[min(cascadeIndex, DDGI_CASCADE_COUNT - 1u)];
}

uint3 GetProbeGridCoord(uint probeIndex, Vector3 gridDimensions)
{
    uint3 dims = max(uint3(gridDimensions), uint3(1, 1, 1));
    uint3 gridCoord;
    gridCoord.x = probeIndex % dims.x;
    gridCoord.y = (probeIndex / dims.x) % dims.y;
    gridCoord.z = probeIndex / (dims.x * dims.y);
    return gridCoord;
}

// Logical grid coordinate in [0, dims-1] (camera-centered window) -> physical toroidal
// storage coordinate in [0, dims-1] (NVIDIA RTXGI-DDGI Infinite Scrolling Volume).
int3 DDGIGetScrollingStorageCoord(int3 logicalCoord, float3 gridDimensions, int3 scrollOffsets)
{
    int3 dims = max(int3(gridDimensions), int3(1, 1, 1));
    return DDGIPositiveMod(logicalCoord + scrollOffsets, dims);
}

uint DDGIGetScrollingProbeIndex(int3 logicalCoord, float3 gridDimensions, int3 scrollOffsets)
{
    int3 dims = max(int3(gridDimensions), int3(1, 1, 1));
    int3 storageCoord = DDGIGetScrollingStorageCoord(logicalCoord, gridDimensions, scrollOffsets);
    return uint(storageCoord.x + storageCoord.y * dims.x + storageCoord.z * (dims.x * dims.y));
}

// Physical probeIndex -> current logical grid coordinate inside the scrolled window.
int3 DDGIGetLogicalCoordFromProbeIndex(uint probeIndex, float3 gridDimensions, int3 scrollOffsets)
{
    int3 dims = max(int3(gridDimensions), int3(1, 1, 1));
    int3 storageCoord = int3(GetProbeGridCoord(probeIndex, gridDimensions));
    return DDGIPositiveMod(storageCoord - scrollOffsets, dims);
}

// Physical probeIndex -> current world-space base position (before relocation offset).
float3 DDGIGetProbeWorldPosition(uint probeIndex,
                                 float3 gridOrigin,
                                 float3 gridSpacing,
                                 float3 gridDimensions,
                                 int3 scrollOffsets)
{
    int3 logicalCoord = DDGIGetLogicalCoordFromProbeIndex(probeIndex, gridDimensions, scrollOffsets);
    return gridOrigin + float3(logicalCoord) * gridSpacing;
}

// Legacy non-scrolling overload kept for compatibility.
float3 GetProbeWorldPosition(uint probeIndex,
                             Vector3 gridOrigin,
                             Vector3 gridSpacing,
                             Vector3 gridDimensions)
{
    return DDGIGetProbeWorldPosition(probeIndex, gridOrigin, gridSpacing, gridDimensions, int3(0, 0, 0));
}

// Returns true if this physical probe slot just entered the volume on the leading edge
// of this frame's scroll step (so its history must be reset and traced immediately).
bool DDGIIsScrolledProbe(uint probeIndex,
                         float3 gridDimensions,
                         int3 scrollOffsets,
                         int3 scrollDelta)
{
    if (all(scrollDelta == 0))
        return false;

    int3 dims = max(int3(gridDimensions), int3(1, 1, 1));
    int3 logicalCoord = DDGIGetLogicalCoordFromProbeIndex(probeIndex, gridDimensions, scrollOffsets);

    bool scrolledX = (scrollDelta.x > 0 && logicalCoord.x >= dims.x - scrollDelta.x) ||
                     (scrollDelta.x < 0 && logicalCoord.x < -scrollDelta.x);
    bool scrolledY = (scrollDelta.y > 0 && logicalCoord.y >= dims.y - scrollDelta.y) ||
                     (scrollDelta.y < 0 && logicalCoord.y < -scrollDelta.y);
    bool scrolledZ = (scrollDelta.z > 0 && logicalCoord.z >= dims.z - scrollDelta.z) ||
                     (scrollDelta.z < 0 && logicalCoord.z < -scrollDelta.z);
    return scrolledX || scrolledY || scrolledZ;
}

float4 QuaternionFromAxisAngle(float3 axis, float angle)
{
    float s, c;
    sincos(angle * 0.5f, s, c);
    return float4(axis * s, c);
}

/**
 * Rotate vector v with quaternion q.
 */
float3 DDGIQuaternionRotate(float3 v, float4 q)
{
    float3 b = q.xyz;
    float b2 = dot(b, b);
    return (v * (q.w * q.w - b2) + b * (dot(v, b) * 2.f) + cross(b, v) * (q.w * 2.f));
}

/**
 * Quaternion conjugate.
 * For unit quaternions, conjugate equals inverse.
 * Use this to create a quaternion that rotates in the opposite direction.
 */
float4 DDGIQuaternionConjugate(float4 q)
{
    return float4(-q.xyz, q.w);
}

float3 SphericalFibonacci(uint sampleIndex, uint numSamples)
{
    float b = (sqrt(5.0) * 0.5 + 0.5) - 1.0;
    float phi = TWO_PI * b;

    float theta = phi * sampleIndex;
    float cosPhi = 1.0 - (float(sampleIndex) + 0.5) * rcp(float(numSamples)) * 2.0;
    float sinPhi = sqrt(saturate(1.0 - cosPhi * cosPhi));

    return float3(cos(theta) * sinPhi, cosPhi, sin(theta) * sinPhi);
}

float3 DDGIGetProbeRayDir(uint sampleIndex,
                          uint numSamples,
                          Vector4 randomRotation)
{
    bool isFixedRay = sampleIndex < RELOCATE_RAY_COUNT;
    sampleIndex = isFixedRay ? sampleIndex : sampleIndex - RELOCATE_RAY_COUNT;
    numSamples = isFixedRay
                     ? RELOCATE_RAY_COUNT
                     : numSamples - RELOCATE_RAY_COUNT;

    // 4. 判断是否为固定光线 (参考 NVIDIA 策略)
    // 0-31 条光线不参与随机旋转，用于几何定位
    float3 dir = SphericalFibonacci(sampleIndex, numSamples);
    [branch]
    if (isFixedRay)
    {
        return normalize(dir);
    }

    return normalize(DDGIQuaternionRotate(dir, DDGIQuaternionConjugate(randomRotation)));
}

/**
 * Returns the largest component of the vector.
 */
float DDGIMaxComponent(float3 a)
{
    return max(a.x, max(a.y, a.z));
}


float DDGILinearRGBToLuminance(float3 rgb)
{
    const float3 LuminanceWeights = float3(0.2126, 0.7152, 0.0722);
    return dot(rgb, LuminanceWeights);
}

float DDGI_Shadow_Visibity(float3 PositionWS,
                           float3 NormalWS,
                           float3 normalBias,
                           float3 ToLight,
                           RaytracingAccelerationStructure SceneTLAS)
{
    RayDesc shadowRayDesc;
    shadowRayDesc.Origin = PositionWS + NormalWS * normalBias;
    shadowRayDesc.Direction = ToLight;
    shadowRayDesc.TMin = 0.001f;
    shadowRayDesc.TMax = DXR_SHADOW_MAX;

    RayData shadowPayload = (RayData)0;
    TraceRay(SceneTLAS,
             RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER,
             0xFF,
             0,
             1,
             0,
             shadowRayDesc,
             shadowPayload
        );

    return shadowPayload.hitDist < 0.f;
}

float DDGI_Query_Shadow_Visibity(float3 PositionWS,
                                 float3 NormalWS,
                                 float3 normalBias,
                                 float3 ToLight,
                                 RaytracingAccelerationStructure SceneTLAS)
{
    RayDesc shadowRayDesc;
    shadowRayDesc.Origin = PositionWS + NormalWS * normalBias;
    shadowRayDesc.Direction = ToLight;
    shadowRayDesc.TMin = 0.f;
    shadowRayDesc.TMax = DXR_SHADOW_MAX;

    const uint rayFlags = RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER;
    RayQuery<rayFlags> q;

    q.TraceRayInline(SceneTLAS, rayFlags, 0xFF, shadowRayDesc);
    while (q.Proceed());

    [branch]
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        return 0.f;
    }

    return 1.f;
}

uint HashUV(uint2 uv)
{
    return uv.x * 397 + uv.y;
}
float3 GetJitteredDirection(float3 meanDir,
                            float spread,
                            uint probeIndex,
                            uint rayIndex,
                            uint frameIndex,
                            Texture2D<float3> blueNoiseTex)
{
    uint2 texDim;
    blueNoiseTex.GetDimensions(texDim.x, texDim.y);

    uint jitterHash = HashUV(uint2(probeIndex, frameIndex));
    uint2 sampleUV = uint2(rayIndex % texDim.x, rayIndex / texDim.x);
    sampleUV = (sampleUV + uint2(jitterHash, jitterHash >> 16)) % texDim;

    float3 bnSample = blueNoiseTex.Load(uint3(sampleUV, 0));

    float phi = 2.0f * PI * bnSample.r;
    float cosTheta = 1.0f - bnSample.g * spread;
    float sinTheta = sqrt(max(0.0f, 1.0f - cosTheta * cosTheta));

    float3 localDirJittered = float3(cos(phi) * sinTheta,
                                     sin(phi) * sinTheta,
                                     cosTheta);

    float3 tangent, bitangent;
    float3 v = meanDir;
    if (abs(v.z) < 0.999f)
        tangent = normalize(cross(v, float3(0, 0, 1)));
    else
        tangent = normalize(cross(v, float3(1, 0, 0)));
    bitangent = cross(v, tangent);

    return normalize(localDirJittered.x * tangent +
                     localDirJittered.y * bitangent +
                     localDirJittered.z * meanDir);
}

// gridOrigin is the world-space min corner of logical cell (0,0,0).
// Returns 1.0 inside the probe volume and fades smoothly to 0.0 over 1 spacing outside.
float DDGIGetVolumeBlendWeight(float3 positionWS,
                               float3 gridOrigin,
                               float3 gridSpacing,
                               float3 gridDimensions)
{
    float3 halfExtent = gridSpacing * (gridDimensions - 1.0f) * 0.5f;
    float3 volumeCenter = gridOrigin + halfExtent;
    float3 delta = abs(positionWS - volumeCenter) - halfExtent;
    if (all(delta <= 0.0f))
        return 1.0f;

    float volumeBlendWeight = 1.0f;
    volumeBlendWeight *= (1.0f - saturate(delta.x * rcp(max(gridSpacing.x, 1e-4f))));
    volumeBlendWeight *= (1.0f - saturate(delta.y * rcp(max(gridSpacing.y, 1e-4f))));
    volumeBlendWeight *= (1.0f - saturate(delta.z * rcp(max(gridSpacing.z, 1e-4f))));
    return volumeBlendWeight;
}

float3 EvaluateDirectLight(RayData rayData,
                           float normalBias,
                           float viewBias,
                           RaytracingAccelerationStructure sceneTLAS,
                           LightData lightData)
{
    float3 toLight = normalize(lightData.toLight);
    float visibility = DDGI_Shadow_Visibity(rayData.Position, rayData.Normal, normalBias, toLight, sceneTLAS);
    if (visibility <= 0.f)
        return 0.f;

    float NoL = max(dot(rayData.ShadingNormal, toLight), 0.f);
    return lightData.color * lightData.intensity * NoL * visibility;
}

float3 directDiffuseLight(RayData rayData,
                          float normalBias,
                          float viewBias,
                          RaytracingAccelerationStructure sceneTLAS,
                          LightData lightData)
{
    float3 brdf = rayData.Albedo * INV_PI;
    float3 lighting = 0.f;

    lighting += EvaluateDirectLight(rayData, normalBias, viewBias, sceneTLAS, lightData);

    return brdf * lighting;
}

void DDGI_Store_Probe_RAY_MISS(RWStructuredBuffer<GIData> giData, UINT writeIndex, float3 radiance)
{
    giData[writeIndex].Irradiance = radiance;
    giData[writeIndex].Distance = 1e27f;
}

void DDGI_Store_Probe_RAY_BackFace_Hit(RWStructuredBuffer<GIData> giData, UINT writeIndex, float hitDist)
{
    giData[writeIndex].Distance = hitDist * -0.2f;
}

void DDGI_Store_Probe_RAY_FrontFace_Hit(RWStructuredBuffer<GIData> giData, UINT writeIndex, float hitDist)
{
    giData[writeIndex].Distance = hitDist;
}
void DDGI_Store_Probe_RAY_FrontFace_Hit(RWStructuredBuffer<GIData> giData,
                                        UINT writeIndex,
                                        float hitDist,
                                        float3 radiance)
{
    giData[writeIndex].Irradiance = radiance;
    giData[writeIndex].Distance = hitDist;
}
#endif