#pragma once

// Page size
#define VSM_LOG2_PAGE_SIZE 7u
#define VSM_PAGE_SIZE (1u << VSM_LOG2_PAGE_SIZE)

// 每层 32x32 页 = 4096x4096 虚拟分辨率
#define VSM_DIM_PAGES         32u

// Page table size
#define VSM_LOG2_DIM_PAGES 5u
#define VSM_DIM_PAGES (1u << VSM_LOG2_DIM_PAGES)

// Clipmap 层数
#define VSM_CLIPMAP_COUNT 4u

#define VSM_MAX_MIP_LEVELS (VSM_LOG2_DIM_PAGES + 1u)

#define VSM_MAX_RESOLUTION_XY (VSM_DIM_PAGES * VSM_PAGE_SIZE)

#define VSM_DEPTH_CLEAR_UINT  0x3F800000u // asuint(1.0f)，正向 Z 最远深度初始值
#define VSM_PT_VALID_BIT      0x80000000u // 1 = 已映射物理槽
#define VSM_PT_DIRTY_BIT      0x40000000u // 1 = 本帧需光栅化；0 = 复用缓存不覆写