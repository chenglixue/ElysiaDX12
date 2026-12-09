#pragma once

// Shared Virtual Shadow Map architectural limits & bit masks (Standard-Z: near = 0.0, far = 1.0).
// Runtime layout values (FirstLevel, ClipmapCount, DimPages, PhysicalPool) come from
// UserData::vsmParameter / FVirtualShadowMapClipmapConfig rather than compile-time hardcoding.

// Physical / virtual page tile size (fixed 128x128 texels, matching UE5 VSM_LOG2_PAGE_SIZE).
#define VSM_LOG2_PAGE_SIZE    7u
#define VSM_PAGE_SIZE         (1u << VSM_LOG2_PAGE_SIZE)
#define VSM_PAGE_SIZE_MASK    (VSM_PAGE_SIZE - 1u)

// Supported virtual page-table dimension bounds (32 = 4K, 64 = 8K, 128 = 16K).
#define VSM_DEFAULT_LOG2_DIM_PAGES 5u
#define VSM_DEFAULT_DIM_PAGES      (1u << VSM_DEFAULT_LOG2_DIM_PAGES)
#define VSM_MAX_LOG2_DIM_PAGES     7u
#define VSM_MAX_DIM_PAGES          (1u << VSM_MAX_LOG2_DIM_PAGES)
#define VSM_MAX_MIP_LEVELS         (VSM_MAX_LOG2_DIM_PAGES + 1u)
#define VSM_MAX_RESOLUTION_XY      (VSM_MAX_DIM_PAGES * VSM_PAGE_SIZE)

// UE5 clipmap uses 4 flip-radii across the full ortho width (HalfLevelDim = 2 * R, SnapSize = R).
#define VSM_CLIPMAP_RADII_PER_LEVEL 4u

// Dynamic clipmap level count & absolute FirstLevel bounds.
#define VSM_MIN_CLIPMAP_COUNT 1u
#define VSM_MAX_CLIPMAP_COUNT 16u
#define VSM_MIN_FIRST_LEVEL   (-4)
#define VSM_MAX_FIRST_LEVEL   16

// Standard-Z (near 0.0, far 1.0): clear physical depth pages to asuint(1.0f) and write with InterlockedMin.
#define VSM_DEPTH_CLEAR_UINT  0x3F800000u

// Page table entry bit layout:
//   [0..9]   : physical page X (0..1023)
//   [10..19] : physical page Y (0..1023)
//   [30]     : dirty / needs rasterization this frame (1 = render, 0 = reuse cached page)
//   [31]     : valid mapping bit (1 = mapped to a physical slot)
#define VSM_PT_VALID_BIT      0x80000000u
#define VSM_PT_DIRTY_BIT      0x40000000u
