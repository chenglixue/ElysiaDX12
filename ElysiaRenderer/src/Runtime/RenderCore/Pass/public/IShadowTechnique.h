#pragma once
#include <functional>
#include <memory>
#include <vector>
#include "Runtime/RenderCore/public/ShadowUtility.h"

namespace ElysiaCore
{
    class DX12Device;
    class DX12GraphicsContext;
}

namespace ElysiaHelper
{
    class GPUTimestamps;
}

namespace ElysiaRenderer
{
    class DX12Camera;
    class Material;
    class RenderTexture;
    struct PassData;
    struct RenderItem;

    struct ShadowEvalContext
    {
        ElysiaCore::DX12Device* pDevice = nullptr;
        ElysiaCore::DX12GraphicsContext* pCommand = nullptr;
        DX12Camera* pCamera = nullptr;
        ElysiaHelper::GPUTimestamps* pGPUTimer = nullptr;
        const std::vector<RenderItem>* pRenderList = nullptr;
        RenderTexture* pShadowMaskRT = nullptr;
        UINT shadowMaskWidth = 0;
        UINT shadowMaskHeight = 0;

        // Helper provided by ShadowCoordinatorPass to bind PER_FRAME_SPACE / PER_PASS_SPACE
        // for any technique-owned Material without duplicating BasePass upload logic.
        std::function<void(Material*, PassData&, UINT8)> bindSpaceResource;

        // Helper provided by ShadowCoordinatorPass to clear pShadowMaskRT to 1.0 (fully lit)
        // and leave it in D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE.
        std::function<void(RenderTexture*)> clearShadowMaskToLit;
    };

    class IShadowTechnique
    {
    public:
        virtual ~IShadowTechnique() = default;

        virtual ShadowMethod GetMethod() const = 0;
        virtual const char* GetName() const = 0;

        // Allocate technique-specific resources and build shaders/PSOs.
        virtual void Activate(ElysiaCore::DX12Device* pDevice) = 0;

        // Release technique-specific resources. Caller ensures GPU is idle beforehand.
        virtual void Deactivate() = 0;

        // Rebuild quality/resolution-dependent resources (e.g., ShadowQuality changed).
        virtual void OnSettingsChanged() = 0;

        // Re-resolve shader keyword variants and PSOs (also called during PSO precaching).
        virtual void UpdatePipeline() = 0;

        // Generate current frame's un-filtered shadow visibility into ctx.pShadowMaskRT (R8_UNORM).
        // On return, ctx.pShadowMaskRT must be in D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE.
        virtual void Execute(ShadowEvalContext& ctx) = 0;

        // Optional 2D shadow map texture for DebugMode::ShadowMap (nullptr if not applicable).
        virtual RenderTexture* GetDebugShadowMapRT() const { return nullptr; }
        virtual RenderTexture* GetDebugVisualizeRT() const { return nullptr; }
    };

    std::unique_ptr<IShadowTechnique> CreateShadowTechnique(ShadowMethod method);
}
