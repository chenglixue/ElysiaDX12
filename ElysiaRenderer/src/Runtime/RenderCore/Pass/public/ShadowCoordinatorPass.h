#pragma once
#include <array>
#include <memory>
#include "BasePass.h"
#include "IShadowTechnique.h"
#include "Runtime/RenderCore/public/RenderPassResourceManager.h"
#include "Runtime/RenderCore/public/RenderResource.h"

namespace ElysiaRenderer
{
    class ShadowCoordinatorPass : public BasePass
    {
    public:
        struct RenderTextureIDs
        {
            static inline size_t ShadowMaskRTID = PropertyToID(L"Shadow Mask RT");
        };

        static constexpr UINT m_ShadowMaskRTCount = 2;

        ShadowCoordinatorPass();
        virtual ~ShadowCoordinatorPass() override;

        virtual void Configure() override;
        virtual void Render(ElysiaEngine::FrameContext& context) override;
        virtual void UpdatePipeline() override;
        virtual void OnShadowResolutionChanged() override;
        virtual void Dispose() override;

        IShadowTechnique* GetActiveTechnique() const { return m_pActiveTechnique.get(); }
        RenderTexture* GetCurrentShadowMaskRT() const { return m_pShadowMaskRTs[m_writeIndex]; }

    private:
#define SHADOW_COORDINATOR_PASS_LIST(X) \
        X(SHADOW_TAA_PASS,   "public\\CS_ScreenSpaceShadow.hlsl", true, ShadowTAA) \
        X(SHADOW_CLEAR_PASS, "public\\CS_ScreenSpaceShadow.hlsl", true, ClearShadowMask)
        DECLARE_SHADER_PASSES(SHADOW_COORDINATOR_PASS_LIST, SHADOW_COORDINATOR_PASS_COUNT);
#undef SHADOW_COORDINATOR_PASS_LIST

        struct ShaderIDs
        {
            static inline size_t g_ShadowMaskTexIndex = PropertyToID(L"g_ShadowMaskTexIndex");
            static inline size_t g_HistoryTexIndex = PropertyToID(L"g_HistoryTexIndex");
            static inline size_t g_CurrTexIndex = PropertyToID(L"g_CurrTexIndex");
            static inline size_t g_ShadowMaskTexSize = PropertyToID(L"g_ShadowMaskTexSize");
            static inline size_t g_StaticBlendWeight = PropertyToID(L"g_StaticBlendWeight");
            static inline size_t g_DynamicBlendWeight = PropertyToID(L"g_DynamicBlendWeight");
            static inline size_t g_MaxBlendWeight = PropertyToID(L"g_MaxBlendWeight");
        };

        UINT m_shadowMaskWidth = 0;
        UINT m_shadowMaskHeight = 0;
        int m_writeIndex = 0;
        int m_readIndex = 0;
        bool m_bResetTAAHistory = true;
        bool m_bShadowDataRegistered = false;

        std::array<RenderTexture*, m_ShadowMaskRTCount> m_pShadowMaskRTs = {nullptr, nullptr};
        ShadowData m_shadowData{};

        ShadowMethod m_activeMethod = ShadowMethod::ClassicShadowMap;
        std::unique_ptr<IShadowTechnique> m_pActiveTechnique = nullptr;

        bool SwitchTechniqueIfNeeded(bool waitForGpuIdle);
        void BindSpaceResource(Material* pMaterial, ::ElysiaRenderer::PassData& passData, UINT8 spaceID);
        void ClearShadowMaskToLit(RenderTexture* pTargetRT);
        void DoTAA();
        void PublishShadowData();
    };
}
