#pragma once
#include "Runtime/Developer/public/GPUTimestamps.h"
#include "Runtime/RenderCore/public/RenderItem.h"

namespace ElysiaRenderer
{
    class RenderTexture;
    class DX12Camera;
}

namespace ElysiaEngine
{
    struct FrameContext
    {
        UINT frameID = 0;
        UINT64 frameIndex = 0;
        float deltaTime = 1.0f / 60.0f; // seconds
        // Non-owning pointer to SceneManager::renderList (zero per-frame copy).
        std::vector<ElysiaRenderer::RenderItem>* pRenderList = nullptr;
        std::function<void()> buildUI;
        ElysiaRenderer::DX12Camera* pCamera = nullptr;
        ElysiaHelper::GPUTimestamps* pGPUTimer = nullptr;
        RenderTexture* pResolveRT = nullptr;

        std::vector<ElysiaRenderer::RenderItem>& GetRenderList() noexcept
        {
            static std::vector<ElysiaRenderer::RenderItem> s_empty;
            return pRenderList ? *pRenderList : s_empty;
        }

        const std::vector<ElysiaRenderer::RenderItem>& GetRenderList() const noexcept
        {
            static const std::vector<ElysiaRenderer::RenderItem> s_empty;
            return pRenderList ? *pRenderList : s_empty;
        }
    };
}