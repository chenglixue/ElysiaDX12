#include <private\SharedCommon.hlsli>
#pragma Vertex VS
#pragma Pixel PS

#pragma Rasterizer NoCullNoMS
#pragma Blend Disabled
#pragma Depth Reversed

#define DEBUG_NONE 0
#define DEBUG_AO 1
#define DEBUG_GIPROBE 2
#define DEBUG_NORMAL 3
#define DEBUG_AABB 4
#define DEBUG_BLOOM 5
#define DEBUG_VELOCITY 6
#define DEBUG_GI 7
#define DEBUG_LIGHTING_ONLY 20

cbuffer PassConstant : register(b0, perPassSpace)
{
    Vector4 g_RenderSize;

    Matrix viewMatrix;
    Matrix viewMatrix_I;
    Matrix projMatrix;
    Matrix projMatrix_I;
    Matrix viewProjMatrix;
    Matrix viewProjMatrix_I;

    float3 g_GridDimensions;
    float g_ProbeNormalBias;
    float g_ProbeViewBias;
    float g_DDGIEncodingGamma;
    float3 g_GridOrigin;
    float3 g_GridSpacing;
    float4 g_ProbeScrollOffsets;
    UINT g_CascadeDataBufferIndex;
    UINT g_IrradianceTexIndex;
    UINT g_DistanceTexIndex;
    UINT g_ProbeOffsetsIndex;
    UINT g_ProbeStatesIndex;
    UINT g_ProbeOffsetIndexTexIndex;
    UINT g_ProbeRelocationLUTBufferIndex;
    float4 g_IrradianceTexSize;
    float4 g_DistanceTexSize;
    float3 g_AmbientTint;
    float g_AmbientIntensity;
    UINT g_DebugMode;

    UINT g_SobolNoiseTexIndex;
    UINT g_ShadowMaskTexIndex;
    UINT g_PreIntegrateSSSLUTIndex;
    UINT g_PreIntegrateSSSNDFLUTIndex;
    float g_CurveScale;
    float g_ScatterRadius;
    float g_TransmissionScale;
    float g_TransmissionRange;
    float g_TransmissionEdgeGlow;

    bool g_EnableMultiScatter;
    bool g_EnableR;
    bool g_EnableTT;
    bool g_EnableTRT;

    UINT g_SHCoefficientsBufferIndex;
    UINT g_PreExposureScaleBufferIndex;
    UINT g_PreExposureEnable;
    UINT g_SkyLightEnable;
    float g_SkyLightIntensity;
    float g_SkyLightIndirect;
    float3 g_SkyLightColor;
    float3 g_SkyLightLowerColor;
    UINT g_SkyLightLowerHemisphere;
    UINT g_BRDFLUTIndex;
    UINT g_PrefilteredEnvMapIndex;
    UINT g_EnableSpecularIBL;
}


#include <private\AmbientCubemap.hlsl>
#include <private\ShadingCommon.hlsl>
#include <private\ShadingModel.hlsl>
#include <private\LightCommon.hlsl>
#include <private\Light.hlsl>
#include <private\SpecularIBLCommon.hlsli>
#include <public\GI\Irradiance.hlsl>

float GetPreExposureScale()
{
    if (g_PreExposureEnable == 0)
        return 1.0f;
    RWStructuredBuffer<float2> PreExposureScaleBuffer = ResourceDescriptorHeap[g_PreExposureScaleBufferIndex];
    return PreExposureScaleBuffer[0].g;
}

struct PSInput
{
    float4 positionCS : SV_POSITION;
    float2 uv : TEXCOORD0;
};

struct PSOutput
{
    float4 target0 : SV_TARGET0;
};

PSInput VS(UINT vertexID : SV_VertexID)
{
    PSInput o = (PSInput)0;

    o.uv = float2((vertexID << 1) & 2, vertexID & 2);
    o.positionCS = float4(o.uv.x * 2.0f - 1.0f, 1.0f - o.uv.y * 2.0f, 1.0f, 1.0f);

    // if (vertexID == 0)
    // {
    //     o.positionCS = float4(-1.0f, 1.0f, 1.0f, 1.0f);
    //     o.uv = float2(0.0f, 0.0f);
    // }
    // else if (vertexID == 1)
    // {
    //     o.positionCS = float4(3.0f, 1.0f, 0.0f, 1.0f);
    //     o.uv = float2(2.0f, 0.0f);
    // }
    // else
    // {
    //     o.positionCS = float4(-1.0f, -3.0f, 0.0f, 1.0f);
    //     o.uv = float2(0.0f, 2.0f);
    // }

    return o;
}


PSOutput PS(PSInput i)
{
    PSOutput o = (PSOutput)0;

    float2 screenUV = i.positionCS.xy * g_RenderSize.zw;

    FDecodeGBufferData GBufferData = GetDecodeGBufferData(screenUV);

    // UE VMI_LightingOnly: replace albedo with LightingOnlyBrightness (0.3) and drop specular/emissive.
    if (g_DebugMode == DEBUG_LIGHTING_ONLY)
    {
        const float3 lightingOnlyAlbedo = 0.3f;
        GBufferData.BaseColor = lightingOnlyAlbedo;
        GBufferData.Metallic = 0.0f;
        GBufferData.Specular = 0.0f;
        GBufferData.DiffuseColor = lightingOnlyAlbedo;
        GBufferData.SpecularColor = 0.0f;
        GBufferData.SceneColor = 0.0f;
    }

    float3 positionWS = ComputeWorldSpacePosition(screenUV, GBufferData.Depth, viewProjMatrix_I);

    FInputParams inputParam = (FInputParams)0;
    inputParam.PositionWS = positionWS;
    inputParam.PositionVS = mul(float4(positionWS, 1.f), viewMatrix);
    inputParam.PixelPos = i.positionCS.xy;
    inputParam.objectUV = i.uv;
    inputParam.ScreenUV = i.positionCS.xy / g_RenderSize.xy;
    inputParam.TangentWS = GBufferData.WorldTangent;
    inputParam.NormalWS = GBufferData.WorldNormal;
    inputParam.BitTangentWS = cross(inputParam.TangentWS, inputParam.NormalWS);
    inputParam.ScreenVector = GetScreenVectorWS(cameraPosWS.xyz, positionWS);
    inputParam.ScreenSize = g_RenderSize.xy;

    LightData mainLightData = GetMainLight(mainLight);

    float AO = SampleTexture2D(g_AOIndex, inputParam.ScreenUV, WarpPointSampler);
    if (!g_EnableAO)
    {
        AO = 1;
    }
    float4 lighting = GetDynamicLighting(inputParam, GBufferData, mainLightData, AO);
    // Distant sky SH fallback (used only beyond Cascade 1 outer boundary so far walls never go pitch black).
    float skyHemiOcclusion = lerp(0.35f, 1.0f, inputParam.NormalWS.y * 0.5f + 0.5f);
    float3 skyFallbackIrradiance = CalcIrradiance(inputParam.NormalWS) * PI * skyHemiOcclusion;
    float3 ddgiIrradiance = SampleDDGICascades(inputParam.PositionWS,
                                               inputParam.NormalWS,
                                               inputParam.ScreenVector,
                                               g_ProbeNormalBias,
                                               g_ProbeViewBias,
                                               g_GridDimensions,
                                               g_DDGIEncodingGamma,
                                               g_IrradianceTexSize,
                                               g_IrradianceTexIndex,
                                               g_DistanceTexSize,
                                               g_DistanceTexIndex,
                                               g_ProbeOffsetsIndex,
                                               g_ProbeStatesIndex,
                                               g_CascadeDataBufferIndex,
                                               ClampLinearSampler,
                                               skyFallbackIrradiance);
    float3 IBL = ddgiIrradiance * g_AmbientTint * g_AmbientIntensity * (GBufferData.DiffuseColor.rgb) / PI;
    lighting += float4(IBL, 1.f) * AO;
    if (g_SkyLightEnable != 0)
    {
        float3 skyIrradiance = CalcIrradiance(inputParam.NormalWS);
        if (g_SkyLightLowerHemisphere != 0)
        {
            float down = saturate(-inputParam.NormalWS.y);
            skyIrradiance = lerp(skyIrradiance, g_SkyLightLowerColor, down);
        }
        float3 skyDiffuse = skyIrradiance * g_SkyLightColor * g_SkyLightIntensity * g_SkyLightIndirect;
        skyDiffuse *= GBufferData.DiffuseColor;
        lighting.rgb += skyDiffuse * AO;
    }
    if (g_EnableSpecularIBL != 0u && ShouldReceiveSpecularIndirect(GBufferData.ShadingModelID))
    {
        float NoV = saturate(dot(inputParam.NormalWS, -inputParam.ScreenVector));
        float3 brdfTerm = EvaluateSplitSumBRDF(g_BRDFLUTIndex, GBufferData.SpecularColor, GBufferData.Roughness, NoV);
        float3 prefilteredEnv = SamplePrefilteredEnvByDir(g_PrefilteredEnvMapIndex,
                                                          reflect(inputParam.ScreenVector, inputParam.NormalWS),
                                                          GBufferData.Roughness);
        float specOcc = ComputeSpecularOcclusion(NoV, AO, GBufferData.Roughness);
        // lighting.rgb += prefilteredEnv * brdfTerm * specOcc;
    }
    // Emission
    lighting.rgb += GBufferData.SceneColor * AO;

    switch (g_DebugMode)
    {
    case DEBUG_GI:
        o.target0 = float4(IBL, 1.f);
        return o;
    }

    float PreExposureScale = GetPreExposureScale();
    o.target0 = lighting * PreExposureScale;
    return o;
}