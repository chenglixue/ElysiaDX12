#ifndef LIGHT_COMMON_H
#define LIGHT_COMMON_H

#pragma once

#include "SharedCommon.hlsli"
#include "ShadingModel.hlsl"
#include "LightAccumulator.hlsl"
#include "AmbientCubemap.hlsl"
#include "Light.hlsl"

struct FLightingSplit
{
    float4 DiffuseLighting;
    float4 SpecularLighting;
};

FLightAccumulator AccumulateDynamicLighting(FInputParams inputData,
                                            FDecodeGBufferData GBufferData,
                                            LightData lightData,
                                            float AO)
{
    FLightAccumulator o = (FLightAccumulator)0;
    FShadowTerms Shadow = (FShadowTerms)0;

    float3 V = -inputData.ScreenVector;
    float3 N = GBufferData.WorldNormal;
    float3 L = lightData.toLight;
    float3 MaskedLightColor = lightData.color * lightData.intensity;

    // Single unified shadow-mask contract (R8_UNORM): lighting never samples raw shadow maps
    // directly. For Preintegrated_Skin, Option 2 folds light-space thickness transmission into
    // ShadowMaskRT during shadow projection.
    float shadowMask = SampleTexture2D(g_ShadowMaskTexIndex, inputData.ScreenUV, ClampLinearSampler).r;
    if (!g_EnableShadow)
        shadowMask = 1.f;

    float surfaceShadow = shadowMask;
    if (GBufferData.ShadingModelID == Shading_Model_ID_Preintegrated_Skin)
    {
        surfaceShadow = lerp(GBufferData.CustomData.r, 1.f, shadowMask);
    }
    Shadow.SurfaceShadow = AO * surfaceShadow;

    FDirectLighting directLight = (FDirectLighting)0;
    float NoL = saturate(dot(N, L));
    directLight = EvaluateBxDF(GBufferData, inputData.PositionWS, N, V, L, NoL, Shadow);

    LightAccumulator_AddSplit(o,
                              directLight.Diffuse,
                              directLight.Specular,
                              directLight.Diffuse,
                              Shadow.SurfaceShadow * MaskedLightColor);
    LightAccumulator_AddSplit(o,
                              directLight.Transmission,
                              0,
                              directLight.Transmission,
                              Shadow.SurfaceShadow * MaskedLightColor);
    if (GBufferData.ShadingModelID == Shading_Model_ID_Preintegrated_Skin)
    {
        float3 distortedLight = normalize(L + N * g_TransmissionEdgeGlow);
        float phaseFunction = pow(saturate(dot(V, -distortedLight)), max(1.f, rcp(g_TransmissionRange + 1e-2))) *
                              g_TransmissionScale;
        float backfaceLambert = saturate(dot(-L, N));
        LightAccumulator_AddSplit(o,
                                  directLight.Transmission,
                                  0,
                                  directLight.Transmission,
                                  MaskedLightColor * shadowMask * phaseFunction * backfaceLambert);
    }

    // o.TotalLight = transmissionAttenuation;
    return o;
}

FLightingSplit GetLightAccumulator_ResultSplit(FLightAccumulator LightAccumulator)
{
    float4 RetDiffuse = 0.f;
    float4 RetSpecular = 0.f;

    RetDiffuse.rgb = LightAccumulator.TotalLightDiffuse;
    RetSpecular.rgb = LightAccumulator.TotalLightSpecular;

    FLightingSplit o = (FLightingSplit)0;
    o.DiffuseLighting = RetDiffuse;
    o.SpecularLighting = RetSpecular;

    return o;
}

FLightingSplit GetDynamicLightingSplit(FInputParams inputData,
                                       FDecodeGBufferData GBufferData,
                                       LightData lightData,
                                       float AO)
{
    FLightingSplit o = (FLightingSplit)0;

    FLightAccumulator lightAccumulator = AccumulateDynamicLighting(
        inputData,
        GBufferData,
        lightData,
        AO);
    o = GetLightAccumulator_ResultSplit(lightAccumulator);
    // o.DiffuseLighting = float4(lightAccumulator.TotalLight, 1.f);
    // o.SpecularLighting = 0;

    return o;
}

float4 GetDynamicLighting(FInputParams inputData,
                          FDecodeGBufferData GBufferData,
                          LightData lightData,
                          float AO)
{
    float4 o = 0.f;

    FLightingSplit lighting = (FLightingSplit)0;
    lighting = GetDynamicLightingSplit(inputData, GBufferData, lightData, AO);

    o += lighting.DiffuseLighting;
    o += lighting.SpecularLighting;
    o.a = GBufferData.Opacity;

    return (o);
}

#endif