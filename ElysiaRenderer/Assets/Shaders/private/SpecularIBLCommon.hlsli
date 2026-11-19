#ifndef SPECULAR_IBL_COMMON_HLSLI
#define SPECULAR_IBL_COMMON_HLSLI

#include "private\Common.hlsl"
#include "private\ShadingCommon.hlsl"

float GetSpecularPreExposureScale(UINT bufferIndex, UINT enableFlag)
{
    if (enableFlag == 0u)
        return 1.0f;

    RWStructuredBuffer<float2> preExposureScaleBuffer = ResourceDescriptorHeap[bufferIndex];
    return preExposureScaleBuffer[0].g;
}

bool ShouldReceiveSpecularIndirect(UINT shadingModelID)
{
    return shadingModelID != Shading_Model_ID_Unlit &&
           shadingModelID != Shading_Model_ID_Hair;
}

float ComputeSpecularOcclusion(float NoV, float ao, float roughness)
{
    return saturate(pow(saturate(NoV) + ao, exp2(-16.0f * saturate(roughness) - 1.0f)) - 1.0f + ao);
}

float3 EvaluateSplitSumBRDF(UINT brdfLUTIndex, float3 specularColor, float roughness, float NoV)
{
    float2 lutUV = float2(saturate(NoV), saturate(roughness));
    float2 brdf = SampleTexture2D_LOD(brdfLUTIndex, lutUV, ClampLinearSampler, 0.0f).rg;
    float f90 = F0RGBToMicroOcclusion(specularColor);
    return specularColor * brdf.x + f90 * brdf.y;
}

float3 SamplePrefilteredEnvByDir(UINT envMapIndex, float3 reflectDirWS, float roughness)
{
    TextureCube<float4> envTex = ResourceDescriptorHeap[envMapIndex];
    SamplerState linearSampler = SamplerDescriptorHeap[ClampLinearSampler];

    uint width = 1u, height = 1u, mipLevels = 1u;
    envTex.GetDimensions(0, width, height, mipLevels);

    float maxLod = mipLevels > 1u ? float(mipLevels - 1u) : 0.0f;
    float lod = saturate(roughness) * maxLod;
    return max(envTex.SampleLevel(linearSampler, normalize(reflectDirWS), lod).rgb, 0.0f);
}

float3 SamplePrefilteredEnv(UINT envMapIndex, float3 positionWS, float3 normalWS, float roughness)
{
    float3 viewDirWS = normalize(cameraPosWS.xyz - positionWS);
    float3 reflectDirWS = reflect(-viewDirWS, normalWS);
    return SamplePrefilteredEnvByDir(envMapIndex, reflectDirWS, roughness);
}

#endif
