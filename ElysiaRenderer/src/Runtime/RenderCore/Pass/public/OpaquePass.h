#pragma once
#include "BasePass.h"
#include "Runtime/RenderCore/public/RenderResource.h"

namespace ElysiaRenderer
{
    class RenderTexture;

    class OpaquePass : public BasePass
    {
    public:
        OpaquePass();
        virtual ~OpaquePass() override;

        virtual void Configure() override;
        virtual void Render(ElysiaEngine::FrameContext& context) override;
        virtual void UpdatePipeline() override;

        virtual void Dispose() override;

    private:
#define OPAQUE_LIGHT_PASS_LIST(X) \
        X(DRAW_LIGHT_PASS,         "public\\Opaque.hlsl", false, PS)
        DECLARE_SHADER_PASSES(OPAQUE_LIGHT_PASS_LIST, OPAQUE_LIGHT_PASS_COUNT);
#undef OPAQUE_LIGHT_PASS_LIST
        struct ShaderIDs
        {
            static inline size_t g_DebugMode = PropertyToID(L"g_DebugMode");
            static inline size_t g_RenderSize = PropertyToID(L"g_RenderSize");

            static inline size_t viewMatrix = PropertyToID(L"viewMatrix");
            static inline size_t viewMatrix_I = PropertyToID(L"viewMatrix_I");
            static inline size_t projMatrix = PropertyToID(L"projMatrix");
            static inline size_t projMatrix_I = PropertyToID(L"projMatrix_I");
            static inline size_t viewProjMatrix = PropertyToID(L"viewProjMatrix");
            static inline size_t viewProjMatrix_I = PropertyToID(L"viewProjMatrix_I");

            static inline size_t g_AOIndex = PropertyToID(L"g_AOIndex");
            static inline size_t g_AmbientTint = PropertyToID(L"g_AmbientTint");
            static inline size_t g_AmbientIntensity = PropertyToID(L"g_AmbientIntensity");
            static inline size_t g_ShadowMaskTexIndex = PropertyToID(L"g_ShadowMaskTexIndex");

            static inline size_t g_PreIntegrateSSSLUTIndex = PropertyToID(L"g_PreIntegrateSSSLUTIndex");
            static inline size_t g_PreIntegrateSSSNDFLUTIndex = PropertyToID(L"g_PreIntegrateSSSNDFLUTIndex");
            static inline size_t g_CurveScale = PropertyToID(L"g_CurveScale");
            static inline size_t g_ScatterRadius = PropertyToID(L"g_ScatterRadius");
            static inline size_t g_TransmissionScale = PropertyToID(L"g_TransmissionScale");
            static inline size_t g_TransmissionRange = PropertyToID(L"g_TransmissionRange");
            static inline size_t g_TransmissionEdgeGlow = PropertyToID(L"g_TransmissionEdgeGlow");

            static inline size_t g_EnableMultiScatter = PropertyToID(L"g_EnableMultiScatter");
            static inline size_t g_EnableR = PropertyToID(L"g_EnableR");
            static inline size_t g_EnableTT = PropertyToID(L"g_EnableTT");
            static inline size_t g_EnableTRT = PropertyToID(L"g_EnableTRT");

            static inline size_t g_SHCoefficientsBufferIndex = PropertyToID(L"g_SHCoefficientsBufferIndex");
            static inline size_t g_SkyLightEnable = PropertyToID(L"g_SkyLightEnable");
            static inline size_t g_SkyLightIntensity = PropertyToID(L"g_SkyLightIntensity");
            static inline size_t g_SkyLightIndirect = PropertyToID(L"g_SkyLightIndirect");
            static inline size_t g_SkyLightColor = PropertyToID(L"g_SkyLightColor");
            static inline size_t g_SkyLightLowerColor = PropertyToID(L"g_SkyLightLowerColor");
            static inline size_t g_SkyLightLowerHemisphere = PropertyToID(L"g_SkyLightLowerHemisphere");
            static inline size_t g_SobolNoiseTexIndex = PropertyToID(L"g_SobolNoiseTexIndex");
            static inline size_t g_PreExposureScaleBufferIndex = PropertyToID(L"g_PreExposureScaleBufferIndex");
            static inline size_t g_PreExposureEnable = PropertyToID(L"g_PreExposureEnable");
            static inline size_t g_BRDFLUTIndex = PropertyToID(L"g_BRDFLUTIndex");
            static inline size_t g_PrefilteredEnvMapIndex = PropertyToID(L"g_PrefilteredEnvMapIndex");
            static inline size_t g_EnableSpecularIBL = PropertyToID(L"g_EnableSpecularIBL");
        };

        UINT m_cameraWidth;
        UINT m_cameraHeight;
        TextureManager::Handle m_PreIntegrateSSSLUT;
        TextureManager::Handle m_PreIntegrateSSSNDFLUT;

        void UpdateLightingPassVariant(UINT passID);
        void DrawLightingPass(ElysiaEngine::FrameContext& context);
    };
}