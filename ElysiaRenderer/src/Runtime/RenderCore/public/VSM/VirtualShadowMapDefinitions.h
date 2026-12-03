#pragma once

// Page size
#define VSM_LOG2_PAGE_SIZE 7u
#define VSM_PAGE_SIZE (1u << VSM_LOG2_PAGE_SIZE)

// Page table size
#define VSM_LOG2_DIM_PAGES 5u
#define VSM_DIM_PAGES (1u << VSM_LOG2_DIM_PAGES)

// Clipmap 层数
#define VSM_CLIPMAP_COUNT 4u