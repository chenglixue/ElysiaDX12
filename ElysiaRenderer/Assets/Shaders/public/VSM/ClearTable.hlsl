#include <private\SharedCommon.hlsli>

#define CLEAR_TABLE_THREAD_GROUP [numthreads(CLEAR_TABLE_GROUP_SIZE, CLEAR_TABLE_GROUP_SIZE, 1)]

cbuffer PassConstant : register(b0, perPassSpace)
{
    uint g_ClipmapCount;
    uint g_DimPages;
    uint g_PageRequestUAV;
    uint g_PageTableUAV;
    uint g_AllocCounterUAV;
};

CLEAR_TABLE_THREAD_GROUP
void ClearTablesCS(UINT3 GroupPos : SV_GroupID,
                   UINT3 ThreadPosInGroup : SV_GroupThreadID,
                   UINT GroupIndex : SV_GroupIndex,
                   UINT3 GlobalPos : SV_DispatchThreadID)
{
    UINT2 ThreadPos = GlobalPos.xy;

    BRANCH
    if (IsThreadOutWorkArea(ThreadPos, float2(g_DimPages, g_DimPages * g_ClipmapCount)))
    {
        return;
    }
    BRANCH
    if (ThreadPos.x == 0u && ThreadPos.y == 0u)
    {
        RWStructuredBuffer<uint> allocCounter = ResourceDescriptorHeap[g_AllocCounterUAV];
        allocCounter[0] = 0u;
    }

    RWTexture2D<uint> pageRequest = ResourceDescriptorHeap[g_PageRequestUAV];
    RWTexture2D<uint> pageTable = ResourceDescriptorHeap[g_PageTableUAV];
    pageRequest[ThreadPos] = 0u;
    pageTable[ThreadPos] = 0u;

}