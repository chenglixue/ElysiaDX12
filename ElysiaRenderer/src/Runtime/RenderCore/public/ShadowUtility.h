#pragma once
#include "AOUtility.h"
#include "src/Runtime/RenderCore/public/VSM/VirtualShadowMapDefinitions.h"
#include "Programs/public/Helper.h"

namespace ElysiaRenderer
{
    enum class ShadowMethod : uint8_t
    {
        ClassicShadowMap = 0,
        VirtualShadowMap = 1
    };

    NLOHMANN_JSON_SERIALIZE_ENUM(ShadowMethod,
                                 {
                                     {ShadowMethod::ClassicShadowMap,
                                 "ClassicShadowMap"},
                                 {ShadowMethod::VirtualShadowMap,
                                 "VirtualShadowMap"}
                                 })

    enum class ShadowQuality : uint8_t
    {
        Low = 0,
        Middle = 1,
        High = 2,
        VeryHigh = 3
    };

    NLOHMANN_JSON_SERIALIZE_ENUM(ShadowQuality,
                                 {
                                     {ShadowQuality::Low,
                                 "Low"},
                                 {ShadowQuality::Middle,
                                 "Medium"},
                                 {ShadowQuality::High,
                                 "High"},
                                 {ShadowQuality::VeryHigh,
                                 "VeryHigh"}
                                 })

    enum class ShadowType : uint8_t
    {
        Hard = 0,
        Soft = 1
    };

    NLOHMANN_JSON_SERIALIZE_ENUM(ShadowType,
                                 {
                                     {ShadowType::Hard,
                                 "Hard"},
                                 {ShadowType::Soft,
                                 "Soft"}
                                 })

    inline constexpr UINT kVSMPageSize = VSM_PAGE_SIZE;
    inline constexpr UINT kVSMLog2PageSize = VSM_LOG2_PAGE_SIZE;
    inline constexpr UINT kVSMMinClipmapCount = VSM_MIN_CLIPMAP_COUNT;
    inline constexpr UINT kVSMMaxClipmapCount = VSM_MAX_CLIPMAP_COUNT;
    inline constexpr int kVSMMinFirstLevel = VSM_MIN_FIRST_LEVEL;
    inline constexpr int kVSMMaxFirstLevel = VSM_MAX_FIRST_LEVEL;

    // Per-clipmap virtual page dimension (pages per axis; virtual resolution = dim * 128).
    enum class VSMVirtualPageDim : uint32_t
    {
        Pages32_4K = 32, // 32x32 pages = 4096x4096 virtual resolution (M0 default)
        Pages64_8K = 64, // 64x64 pages = 8192x8192 virtual resolution
        Pages128_16K = 128 // 128x128 pages = 16384x16384 virtual resolution (UE5 default)
    };

    NLOHMANN_JSON_SERIALIZE_ENUM(VSMVirtualPageDim,
                                 {
                                     {VSMVirtualPageDim::Pages32_4K,
                                 "Pages32_4K"},
                                 {VSMVirtualPageDim::Pages64_8K,
                                 "Pages64_8K"},
                                 {VSMVirtualPageDim::Pages128_16K,
                                 "Pages128_16K"}
                                 })

    // Physical page pool grid dimension (pages per axis; total pages = N * N, texture = (N*128)^2 R32_UINT).
    // Mirrors UE r.Shadow.Virtual.MaxPhysicalPages.
    enum class VSMPhysicalPoolPreset : uint32_t
    {
        Pool256_2K = 16, // 16x16 = 256 pages, 2048x2048 (16 MB)
        Pool1024_4K = 32, // 32x32 = 1024 pages, 4096x4096 (64 MB)
        Pool4096_8K = 64 // 64x64 = 4096 pages, 8192x8192 (256 MB)
    };

    NLOHMANN_JSON_SERIALIZE_ENUM(VSMPhysicalPoolPreset,
                                 {
                                     {VSMPhysicalPoolPreset::Pool256_2K,
                                 "Pool256_2K"},
                                 {VSMPhysicalPoolPreset::Pool1024_4K,
                                 "Pool1024_4K"},
                                 {VSMPhysicalPoolPreset::Pool4096_8K,
                                 "Pool4096_8K"}
                                 })

    struct VSMParameter
    {
        // Number of concentric clipmap levels starting at firstLevel (firstLevel .. firstLevel + clipmapCount - 1).
        int clipmapCount = 4;
        // Virtual page grid per clipmap level (32 -> 4K, 64 -> 8K, 128 -> 16K).
        VSMVirtualPageDim virtualPageDim = VSMVirtualPageDim::Pages32_4K;
        // Physical page pool capacity (16x16=256, 32x32=1024, 64x64=4096).
        VSMPhysicalPoolPreset physicalPool = VSMPhysicalPoolPreset::Pool256_2K;
        // UE r.Shadow.Virtual.Clipmap.FirstLevel (meters): absolute level L covers flip radius R(L) = 2^(L + 1).
        // Default firstLevel = 2 -> level 0 covers 8m; with clipmapCount = 4 covers 8m..64m.
        int firstLevel = 2;
        // UE r.Shadow.Virtual.ResolutionLodBiasDirectional (-2 sharper / more pages, +2 coarser / fewer pages).
        float resolutionLodBias = 0.0f;
        // Normal receiver bias in clipmap texels.
        float normalBiasTexels = 2.5f;
        // Minimum ortho depth half-range along light direction (meters); each level uses max(minZHalfRange, radius * 4).
        float minZHalfRange = 150.0f;
    };

    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(VSMParameter,
                                                    clipmapCount,
                                                    virtualPageDim,
                                                    physicalPool,
                                                    firstLevel,
                                                    resolutionLodBias,
                                                    normalBiasTexels,
                                                    minZHalfRange)

    inline UINT ClampVSMClipmapCount(int count)
    {
        if (count < static_cast<int>(kVSMMinClipmapCount))
            return kVSMMinClipmapCount;
        if (count > static_cast<int>(kVSMMaxClipmapCount))
            return kVSMMaxClipmapCount;
        return static_cast<UINT>(count);
    }

    inline int ClampVSMFirstLevel(int level)
    {
        if (level < kVSMMinFirstLevel)
            return kVSMMinFirstLevel;
        if (level > kVSMMaxFirstLevel)
            return kVSMMaxFirstLevel;
        return level;
    }

    inline UINT GetVSMDimPages(VSMVirtualPageDim dim)
    {
        switch (dim)
        {
        case VSMVirtualPageDim::Pages64_8K:
            return 64u;
        case VSMVirtualPageDim::Pages128_16K:
            return 128u;
        case VSMVirtualPageDim::Pages32_4K:
        default:
            return VSM_DEFAULT_DIM_PAGES;
        }
    }

    inline UINT GetVSMPhysicalPoolPagesPerAxis(VSMPhysicalPoolPreset preset)
    {
        switch (preset)
        {
        case VSMPhysicalPoolPreset::Pool1024_4K:
            return 32u;
        case VSMPhysicalPoolPreset::Pool4096_8K:
            return 64u;
        case VSMPhysicalPoolPreset::Pool256_2K:
        default:
            return 16u;
        }
    }

    struct ShadowParameter
    {
        ShadowMethod shadowMethod = ShadowMethod::ClassicShadowMap;
        ShadowType shadowType = ShadowType::Soft;
        ShadowQuality shadowQuality = ShadowQuality::VeryHigh;
        float shadowDepthBias = 0;
        float shadowSlopeDepthBias = 0;
        float shadowMaxSlopeDepthBias = 0;
        float shadowRadius = 1.f;
        float shadowDistance = 50.f;
        bool EnableShadow = true;
        bool EnableTAA = true;
    };

    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ShadowParameter,
                                                    shadowMethod,
                                                    shadowType,
                                                    shadowQuality,
                                                    shadowDepthBias,
                                                    shadowSlopeDepthBias,
                                                    shadowMaxSlopeDepthBias,
                                                    shadowRadius,
                                                    shadowDistance,
                                                    EnableShadow,
                                                    EnableTAA)
}