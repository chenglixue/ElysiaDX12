#include "private\ShadingCommon.hlsl"
#include "private\SSSR\SSSRCommon.hlsli"
#include "private\SpecularIBLCommon.hlsli"

#ifndef SSSR_COMPOSITE_GROUP_SIZE
#define SSSR_COMPOSITE_GROUP_SIZE 8
#endif

cbuffer PassConstant : register(b0, perPassSpace)
{
    Matrix viewMatrix;
    Matrix projMatrix_I;

    float4 g_TargetSize;
    float g_Intensity;

    UINT g_IntersectionOutputTexIndex;
    UINT g_CameraColorUAV;
    UINT g_BRDFLUTIndex;
}

[numthreads(SSSR_COMPOSITE_GROUP_SIZE, SSSR_COMPOSITE_GROUP_SIZE, 1)]
void Composite(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_TargetSize.x || id.y >= g_TargetSize.y)
        return;

    int2 pixelPos = int2(id.xy);
    float rawDepth = LoadTexture2D(OpaqueDepthIndex, pixelPos).r;
    float linear01 = Linear01Depth(rawDepth, g_ZBufferParams);
    if (linear01 >= 0.999f)
        return;

    float4 gbuffer0 = LoadTexture2D(GBuffer0Index, pixelPos);
    UINT shadingModelID = DecodeMaterialFlags(gbuffer0.a);
    if (!ShouldReceiveSpecularIndirect(shadingModelID))
        return;

    float4 gbuffer1 = LoadTexture2D(GBuffer1Index, pixelPos);
    float3 baseColor = gbuffer0.rgb;
    float metallic = gbuffer1.r;
    float specular = gbuffer1.g;
    float roughness = gbuffer1.b;
    float3 specularColor = ComputeF0(specular, baseColor, metallic);

    float3 worldNormal = normalize(DecodeNormal(LoadTexture2D(GBuffer3Index, pixelPos).xyz));
    float2 uv = ((float2)id.xy + 0.5f) * g_TargetSize.zw;
    float3 positionVS = ComputeViewSpacePosition(uv, rawDepth, projMatrix_I);
    float3 viewDirVS = normalize(-positionVS);
    float3 normalVS = TransformNormalFromWSToVS(worldNormal, viewMatrix).xyz;
    float NoV = saturate(dot(normalVS, viewDirVS));

    // IntersectionOutputTex already stores lerp(envIBL, ssrRadiance, confidence) for rays
    // and prefiltered envIBL (with confidence 0) for rough fallbacks, both pre-exposed.
    float4 reflection = LoadTexture2D(g_IntersectionOutputTexIndex, pixelPos);
    float3 specularRadiance = max(reflection.rgb, 0.0f);
    float confidence = saturate(reflection.a);

    float ao = 1.0f;
    if (g_EnableAO)
    {
        ao = SampleTexture2D_LOD(g_AOIndex, uv, WarpPointSampler, 0.0f).r;
    }
    float specOcc = lerp(ComputeSpecularOcclusion(NoV, ao, roughness), 1.0f, confidence);
    float3 brdfTerm = EvaluateSplitSumBRDF(g_BRDFLUTIndex, specularColor, roughness, NoV);
    float3 add = specularRadiance * brdfTerm * specOcc;

    RWTexture2D<float4> color = ResourceDescriptorHeap[g_CameraColorUAV];
    float4 scene = color[pixelPos];
    scene.rgb += add;
    color[pixelPos] = scene;
}
