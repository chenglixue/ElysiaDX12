#include "private\ShadingCommon.hlsl"

#define CULL_GROUP_SIZE 64

cbuffer PassConstant : register(b0, perPassSpace)
{
    Matrix viewProjMatrix;
    Matrix preViewProjMatrix;

    Vector4 g_HIZTexSize;
    Vector4 g_FrustumPlanes[6];

    UINT g_TotalObjectCount;
    UINT g_AABBInstanceDatasIndex;
    UINT g_AllIndirectCommandsIndex;
    UINT g_CulledIndirectCommandsUAVIndex;

    UINT g_CullCounterBufferUAVIndex;
    UINT g_OccludedIndexBufferIndex;
    UINT g_Pass2DispatchArgsUAVIndex;

    UINT g_HIZTexIndex;
    UINT g_HIZMipmapCount;
    UINT g_EnableHIZ;
}

// World-space AABB matching GBufferPass::AABBInstanceData (32 bytes).
struct AABBInstanceData
{
    Vector3 Min;
    float pad0;
    Vector3 Max;
    float pad1;
};

// Raw 64-byte copy matching GBufferPass::IndirectCommand (static_assert(sizeof == 64)).
struct IndirectCommandRaw
{
    uint4 Data0;
    uint4 Data1;
    uint4 Data2;
    uint4 Data3;
};

// Gribb-Hartmann inward-facing frustum planes: dot(plane.xyz, P) + plane.w >= 0 is inside.
bool IsAABBOutsideFrustum(float3 AABBCenter, float3 AABBExtent, float4 FrustumPlanes[6])
{
    [unroll]
    for (int i = 0; i < 6; ++i)
    {
        float4 plane = FrustumPlanes[i];
        float signedDist = dot(plane.xyz, AABBCenter) + plane.w;
        float maxExtent = dot(abs(plane.xyz), AABBExtent);
        if (signedDist + maxExtent < 0.0f)
        {
            return true;
        }
    }
    return false;
}

// Projects an AABB into DX12 screen UV [0, 1] and Standard-Z [0, 1] (near=0, far=1).
// Returns false whenever the AABB should conservatively skip Hi-Z occlusion (treat as visible):
//   - any corner behind or on the camera plane (w <= 0)
//   - nearest corner in front of the near plane (closestZ <= 0)
//   - projected rect entirely outside [0, 1] (e.g. offscreen in previous frame)
bool ProjectAABBForHIZ(float3 AABBCenter,
                       float3 AABBExtent,
                       float4x4 viewProj,
                       out float2 minUV,
                       out float2 maxUV,
                       out float closestZ)
{
    static const float3 kOffsets[8] = {
        float3(-1.0f, -1.0f, -1.0f), float3( 1.0f, -1.0f, -1.0f),
        float3(-1.0f,  1.0f, -1.0f), float3( 1.0f,  1.0f, -1.0f),
        float3(-1.0f, -1.0f,  1.0f), float3( 1.0f, -1.0f,  1.0f),
        float3(-1.0f,  1.0f,  1.0f), float3( 1.0f,  1.0f,  1.0f)
    };

    minUV = float2(1.0e9f, 1.0e9f);
    maxUV = float2(-1.0e9f, -1.0e9f);
    closestZ = 1.0f;

    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        float3 cornerWS = AABBCenter + kOffsets[i] * AABBExtent;
        float4 clipPos = mul(float4(cornerWS, 1.0f), viewProj);
        if (clipPos.w <= 1.0e-4f)
        {
            return false;
        }

        float3 ndc = clipPos.xyz / clipPos.w;
        float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        minUV = min(minUV, uv);
        maxUV = max(maxUV, uv);
        closestZ = min(closestZ, ndc.z);
    }

    if (closestZ <= 0.0f)
    {
        return false;
    }

    if (maxUV.x <= 0.0f || minUV.x >= 1.0f || maxUV.y <= 0.0f || minUV.y >= 1.0f)
    {
        return false;
    }

    minUV = saturate(minUV);
    maxUV = saturate(maxUV);
    return true;
}

// Conservative Standard-Z Hi-Z test (near=0, far=1):
// Returns true ONLY if every Hi-Z texel covering the projected AABB is strictly closer than closestZ.
bool IsOccludedByHIZ(float3 AABBCenter, float3 AABBExtent, float4x4 testViewProj)
{
    float2 minUV, maxUV;
    float closestZ;
    if (!ProjectAABBForHIZ(AABBCenter, AABBExtent, testViewProj, minUV, maxUV, closestZ))
    {
        return false;
    }

    float2 rectTexels = (maxUV - minUV) * g_HIZTexSize.xy;
    float maxDim = max(rectTexels.x, rectTexels.y);
    int maxMip = max((int)g_HIZMipmapCount - 1, 0);
    int mipLevel = (maxDim > 1.0f) ? (int)ceil(log2(maxDim)) : 0;
    mipLevel = clamp(mipLevel, 0, maxMip);

    Texture2D<float> HIZTex = ResourceDescriptorHeap[g_HIZTexIndex];
    uint mipW = 1u, mipH = 1u, mipLevels = 1u;
    HIZTex.GetDimensions(mipLevel, mipW, mipH, mipLevels);

    int2 maxTexel = max(int2(mipW, mipH) - int2(1, 1), int2(0, 0));
    int2 tMin = clamp(int2(floor(minUV * float2(mipW, mipH))), int2(0, 0), maxTexel);
    int2 tMax = clamp(int2(floor(maxUV * float2(mipW, mipH))), tMin, maxTexel);

    // Guarantee the covered footprint fits inside a 2x2 texel block (no missed interior texels).
    if ((tMax.x - tMin.x > 1 || tMax.y - tMin.y > 1) && mipLevel < maxMip)
    {
        mipLevel += 1;
        HIZTex.GetDimensions(mipLevel, mipW, mipH, mipLevels);
        maxTexel = max(int2(mipW, mipH) - int2(1, 1), int2(0, 0));
        tMin = clamp(int2(floor(minUV * float2(mipW, mipH))), int2(0, 0), maxTexel);
        tMax = clamp(int2(floor(maxUV * float2(mipW, mipH))), tMin, maxTexel);
    }

    float d00 = HIZTex.Load(int3(tMin.x, tMin.y, mipLevel));
    float d10 = HIZTex.Load(int3(tMax.x, tMin.y, mipLevel));
    float d01 = HIZTex.Load(int3(tMin.x, tMax.y, mipLevel));
    float d11 = HIZTex.Load(int3(tMax.x, tMax.y, mipLevel));
    float farthestOccluderZ = max(max(d00, d10), max(d01, d11));

    return closestZ > (farthestOccluderZ + 1.0e-5f);
}

// CounterBuffer layout:
//   [0] = Pass 1 visible draw count
//   [1] = Pass 1 Hi-Z occluded candidate count (input size for Pass 2)
//   [2] = Pass 2 newly-visible (disoccluded) draw count
//   [3] = Unused / reserved
[numthreads(1, 1, 1)]
void ClearCounterBuffer(uint3 GlobalID : SV_DispatchThreadID)
{
    RWStructuredBuffer<UINT> CounterBuffer = ResourceDescriptorHeap[g_CullCounterBufferUAVIndex];
    CounterBuffer[0] = 0u;
    CounterBuffer[1] = 0u;
    CounterBuffer[2] = 0u;
    CounterBuffer[3] = 0u;
}

// Pass 1: Test all objects against current frustum + previous-frame Hi-Z (using preViewProjMatrix).
//   - Visible  -> compact directly into CulledIndirectCommands[0..Counter[0]-1]
//   - Occluded -> record object index into OccludedIndexBuffer[0..Counter[1]-1] for Pass 2 re-test
[numthreads(CULL_GROUP_SIZE, 1, 1)]
void GBuffer_Culling_Pass1(uint3 GlobalID : SV_DispatchThreadID)
{
    const UINT objIndex = GlobalID.x;
    bool bVisible = false;
    bool bOccluded = false;

    if (objIndex < g_TotalObjectCount)
    {
        StructuredBuffer<AABBInstanceData> AABBDatas = ResourceDescriptorHeap[g_AABBInstanceDatasIndex];
        AABBInstanceData AABBData = AABBDatas[objIndex];
        float3 AABBCenter = (AABBData.Max + AABBData.Min) * 0.5f;
        float3 AABBExtent = max((AABBData.Max - AABBData.Min) * 0.5f, 0.0f);

        if (!IsAABBOutsideFrustum(AABBCenter, AABBExtent, g_FrustumPlanes))
        {
            if (g_EnableHIZ != 0u && IsOccludedByHIZ(AABBCenter, AABBExtent, preViewProjMatrix))
            {
                bOccluded = true;
            }
            else
            {
                bVisible = true;
            }
        }
    }

    // Wave-aggregated atomic append for Pass 1 visible commands.
    UINT waveVisibleCount = WaveActiveCountBits(bVisible);
    UINT laneVisibleOffset = WavePrefixCountBits(bVisible);
    UINT baseVisibleIndex = 0u;
    if (WaveIsFirstLane() && waveVisibleCount > 0u)
    {
        RWStructuredBuffer<UINT> CounterBuffer = ResourceDescriptorHeap[g_CullCounterBufferUAVIndex];
        InterlockedAdd(CounterBuffer[0], waveVisibleCount, baseVisibleIndex);
    }
    baseVisibleIndex = WaveReadLaneFirst(baseVisibleIndex);
    if (bVisible)
    {
        StructuredBuffer<IndirectCommandRaw> AllCommands = ResourceDescriptorHeap[g_AllIndirectCommandsIndex];
        RWStructuredBuffer<IndirectCommandRaw> CulledCommands = ResourceDescriptorHeap[g_CulledIndirectCommandsUAVIndex];
        CulledCommands[baseVisibleIndex + laneVisibleOffset] = AllCommands[objIndex];
    }

    // Wave-aggregated atomic append for occluded candidates to re-test in Pass 2.
    UINT waveOccludedCount = WaveActiveCountBits(bOccluded);
    UINT laneOccludedOffset = WavePrefixCountBits(bOccluded);
    UINT baseOccludedIndex = 0u;
    if (WaveIsFirstLane() && waveOccludedCount > 0u)
    {
        RWStructuredBuffer<UINT> CounterBuffer = ResourceDescriptorHeap[g_CullCounterBufferUAVIndex];
        InterlockedAdd(CounterBuffer[1], waveOccludedCount, baseOccludedIndex);
    }
    baseOccludedIndex = WaveReadLaneFirst(baseOccludedIndex);
    if (bOccluded)
    {
        RWStructuredBuffer<UINT> OccludedIndices = ResourceDescriptorHeap[g_OccludedIndexBufferIndex];
        OccludedIndices[baseOccludedIndex + laneOccludedOffset] = objIndex;
    }
}

// Compute exact indirect dispatch dimensions for Pass 2 from CounterBuffer[1] (occluded count).
[numthreads(1, 1, 1)]
void PreparePass2DispatchArgs(uint3 GlobalID : SV_DispatchThreadID)
{
    RWStructuredBuffer<UINT> CounterBuffer = ResourceDescriptorHeap[g_CullCounterBufferUAVIndex];
    RWStructuredBuffer<UINT> DispatchArgs = ResourceDescriptorHeap[g_Pass2DispatchArgsUAVIndex];

    UINT occludedCount = CounterBuffer[1];
    DispatchArgs[0] = (occludedCount + (CULL_GROUP_SIZE - 1u)) / CULL_GROUP_SIZE;
    DispatchArgs[1] = 1u;
    DispatchArgs[2] = 1u;
}

// Pass 2: Re-test ONLY Pass-1 occluded candidates against fresh current-frame Hi-Z (using viewProjMatrix).
// Newly disoccluded objects are compacted into CulledIndirectCommands[0..Counter[2]-1] and drawn without clear.
[numthreads(CULL_GROUP_SIZE, 1, 1)]
void GBuffer_Culling_Pass2(uint3 GlobalID : SV_DispatchThreadID)
{
    RWStructuredBuffer<UINT> CounterBuffer = ResourceDescriptorHeap[g_CullCounterBufferUAVIndex];
    UINT occludedCount = CounterBuffer[1];
    UINT listIndex = GlobalID.x;

    UINT objIndex = 0u;
    bool bVisible = false;

    if (listIndex < occludedCount)
    {
        StructuredBuffer<UINT> OccludedIndices = ResourceDescriptorHeap[g_OccludedIndexBufferIndex];
        objIndex = OccludedIndices[listIndex];

        if (objIndex < g_TotalObjectCount)
        {
            StructuredBuffer<AABBInstanceData> AABBDatas = ResourceDescriptorHeap[g_AABBInstanceDatasIndex];
            AABBInstanceData AABBData = AABBDatas[objIndex];
            float3 AABBCenter = (AABBData.Max + AABBData.Min) * 0.5f;
            float3 AABBExtent = max((AABBData.Max - AABBData.Min) * 0.5f, 0.0f);

            bVisible = !IsOccludedByHIZ(AABBCenter, AABBExtent, viewProjMatrix);
        }
    }

    UINT waveVisibleCount = WaveActiveCountBits(bVisible);
    UINT laneVisibleOffset = WavePrefixCountBits(bVisible);
    UINT baseVisibleIndex = 0u;
    if (WaveIsFirstLane() && waveVisibleCount > 0u)
    {
        InterlockedAdd(CounterBuffer[2], waveVisibleCount, baseVisibleIndex);
    }
    baseVisibleIndex = WaveReadLaneFirst(baseVisibleIndex);
    if (bVisible)
    {
        StructuredBuffer<IndirectCommandRaw> AllCommands = ResourceDescriptorHeap[g_AllIndirectCommandsIndex];
        RWStructuredBuffer<IndirectCommandRaw> CulledCommands = ResourceDescriptorHeap[g_CulledIndirectCommandsUAVIndex];
        CulledCommands[baseVisibleIndex + laneVisibleOffset] = AllCommands[objIndex];
    }
}
