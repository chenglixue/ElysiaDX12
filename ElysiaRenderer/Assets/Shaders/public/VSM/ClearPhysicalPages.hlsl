#include <private/SharedCommon.hlsli>
#include <private/VSMCommon.hlsli>

#define CLEAR_PHYSICAL_PAGES_THREAD_GROUP [numthreads(CLEAR_PHYSICAL_PAGES_GROUP_SIZE * CLEAR_PHYSICAL_PAGES_GROUP_SIZE, 1, 1)]

cbuffer PassConstant : register(b0, perPassSpace)
{
    uint g_PhysPoolPagesX;
    uint g_MaxPhysPages;
    uint g_AllocCounterSRV;
    uint g_PhysicalPoolUAV;
};

CLEAR_PHYSICAL_PAGES_THREAD_GROUP
void ClearPhysicalPagesCS(UINT3 GroupPos : SV_GroupID,
                          UINT3 ThreadPosInGroup : SV_GroupThreadID,
                          UINT GroupIndex : SV_GroupIndex,
                          UINT3 GlobalPos : SV_DispatchThreadID)
{
    StructuredBuffer<uint> AllocCounter = ResourceDescriptorHeap[g_AllocCounterSRV];
    uint ActivePages = min(AllocCounter[0], g_MaxPhysPages);

    BRANCH
    if (GroupPos.x >= ActivePages)
    {
        return;
    }

    uint2 LocalXY = uint2(ThreadPosInGroup.x & 15u, ThreadPosInGroup.x >> 4u);

    RWTexture2D<uint> PhysicalPool = ResourceDescriptorHeap[g_PhysicalPoolUAV];
    uint2 PageOrigin = VSMPhysIndexToPage(GroupPos.x, g_PhysPoolPagesX) * VSM_PAGE_SIZE;
    static const uint kTexelsPerAxis = VSM_PAGE_SIZE / CLEAR_PHYSICAL_PAGES_GROUP_SIZE;

    UNROLL
    for (uint dy = 0u; dy < kTexelsPerAxis; ++dy)
    {
        UNROLL
        for (uint dx = 0u; dx < kTexelsPerAxis; ++dx)
        {
            uint2 Offset = LocalXY + uint2(dx, dy) * CLEAR_PHYSICAL_PAGES_GROUP_SIZE;
            PhysicalPool[PageOrigin + Offset] = VSM_DEPTH_CLEAR_UINT;
        }
    }
}