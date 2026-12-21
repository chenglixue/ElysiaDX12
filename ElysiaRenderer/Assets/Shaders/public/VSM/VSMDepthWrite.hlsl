#include <private/SharedCommon.hlsli>
#include <private/VSMCommon.hlsli>

#pragma Vertex VS
#pragma Pixel PS
#pragma Rasterizer BackFaceCullNoZClip
#pragma Blend Disabled
#pragma Depth Disabled

struct MeshData
{
    Matrix world_M;
    float opacity;
    float cutoff;
    UINT baseColorTexIndex;
    UINT vertexOffset;
    UINT indexOffset;
    UINT3 pad;
};

cbuffer MaterialConstant : register(b0, perMaterialSpace)
{
    UINT meshDataBufferIndex;
    UINT meshDataIndex;
};

cbuffer PassConstant : register(b0, perPassSpace)
{
    UINT g_ClipmapIndex;
    UINT g_DimPages;
    UINT g_CascadeBufferSRV;
    UINT g_PageTableSRV;
    UINT g_PhysicalPoolUAV;
};

struct VSInput
{
    float3 positionOS : POSITION;
    float2 uv : TEXCOORD0;
    float3 normalOS : NORMAL;
    float3 tangentOS : TANGENT;
};

struct PSInput
{
    float4 posCS : SV_POSITION;
};

PSInput VS(VSInput i)
{
    StructuredBuffer<MeshData> meshes = ResourceDescriptorHeap[meshDataBufferIndex];
    StructuredBuffer<VSMCascadeData> cascades = ResourceDescriptorHeap[g_CascadeBufferSRV];

    float4 posWS = mul(float4(i.positionOS, 1.0f), meshes[meshDataIndex].world_M);
    PSInput o;
    o.posCS = mul(posWS, cascades[g_ClipmapIndex].LightViewProj);
    return o;
}

void PS(PSInput i)
{
    uint2 vTexel = uint2(i.posCS.xy);
    uint2 vPage = vTexel >> VSM_LOG2_PAGE_SIZE;
    if (any(vPage >= g_DimPages))
        return;

    Texture2D<uint> pageTable = ResourceDescriptorHeap[g_PageTableSRV];
    UINT2 Coord = VSMGetPageTableCoord(g_ClipmapIndex, vPage, g_DimPages);
    uint2 physPage;
    bool bNeedsRender;
    bool bValid = VSMDecodePageTable(pageTable[Coord], physPage, bNeedsRender);
    if (!bValid || !bNeedsRender)
        return;

    uint2 pTexel = physPage * VSM_PAGE_SIZE + (vTexel & VSM_PAGE_SIZE_MASK);
    RWTexture2D<uint> physPool = ResourceDescriptorHeap[g_PhysicalPoolUAV];
    InterlockedMin(physPool[pTexel], asuint(saturate(i.posCS.z)));
}