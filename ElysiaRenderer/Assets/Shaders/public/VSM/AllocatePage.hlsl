#include <private/Common.hlsl>
#include <private/ShadingCommon.hlsl>
#include <private/VSMCommon.hlsli>

#define ALLOCATE_PAGE_THREAD_GROUP [numthreads(ALLOCATE_PAGE_GROUP_SIZE, ALLOCATE_PAGE_GROUP_SIZE, 1)]

cbuffer PassConstant : register(b0, perPassSpace)
{
    uint g_ClipmapCount;
    uint g_DimPages;
    uint g_PhysPoolPagesX;
    uint g_MaxPhysPages;
    uint g_PageRequestSRV;
    uint g_PageTableUAV;
    uint g_AllocCounterUAV;
};

ALLOCATE_PAGE_THREAD_GROUP
void AllocatePagesCS(UINT3 GroupPos : SV_GroupID,
                     UINT3 ThreadPosInGroup : SV_GroupThreadID,
                     UINT GroupIndex : SV_GroupIndex,
                     UINT3 GlobalPos : SV_DispatchThreadID)
{
    UINT2 ReadPos = GlobalPos.xy;
    BRANCH
    if (IsThreadOutWorkArea(ReadPos, float2(g_DimPages, g_DimPages * g_ClipmapCount)))
    {
        return;
    }

    Texture2D<uint> PageRequest = ResourceDescriptorHeap[g_PageRequestSRV];
    BRANCH
    if (PageRequest[ReadPos] == 0)
    {
        return;
    }

    UINT PhysIdx;
    RWStructuredBuffer<uint> AllocCounter = ResourceDescriptorHeap[g_AllocCounterUAV];
    InterlockedAdd(AllocCounter[0], 1u, PhysIdx);

    if (PhysIdx >= g_MaxPhysPages)
    {
        return;
    }

    UINT2 PhysPageX = VSMPhysIndexToPage(PhysIdx, g_PhysPoolPagesX);
    UINT EncodeVal = VSMEncodePageTable(PhysPageX, true);

    RWTexture2D<uint> PageTable = ResourceDescriptorHeap[g_PageTableUAV];
    PageTable[ReadPos] = EncodeVal;
}