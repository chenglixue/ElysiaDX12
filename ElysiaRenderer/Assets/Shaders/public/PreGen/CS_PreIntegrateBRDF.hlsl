#include "private\Common.hlsl"
#include "private\BRDF.hlsl"
#include "private\MonteCarlo.hlsl"

#define BRDF_GROUP_SIZE 8

cbuffer PassConstant : register(b0, perPassSpace)
{
    float4 g_TargetSize;
    UINT g_BRDFLUTUAVIndex;
}

float2 IntegrateBRDF(float NoV, float Roughness)
{
    float3 V;
    V.x = sqrt(max(1.0f - NoV * NoV, 0.0f));
    V.y = 0.0f;
    V.z = NoV;

    float scale = 0.0f;
    float bias = 0.0f;

    float3 N = float3(0.0f, 0.0f, 1.0f);
    float a = max(Roughness, 0.001f);
    a *= a;
    float a2 = a * a;

    const UINT numSamples = 1024u;
    for (UINT i = 0u; i < numSamples; ++i)
    {
        float2 E = Hammersley(i, numSamples, uint2(0u, 0u));
        float3 H = ImportanceSampleGGX(E, a2).xyz;
        float3 L = normalize(2.0f * dot(V, H) * H - V);

        float NoL = saturate(L.z);
        float NoH = saturate(H.z);
        float VoH = saturate(dot(V, H));

        if (NoL > 0.0f)
        {
            float Vis = Vis_SmithJointApprox(a2, NoV, NoL);
            float G_Vis = (4.0f * Vis * NoL * VoH) / max(NoH, 1e-6f);
            float Fc = pow(1.0f - VoH, 5.0f);

            scale += (1.0f - Fc) * G_Vis;
            bias += Fc * G_Vis;
        }
    }

    return float2(scale, bias) / float(numSamples);
}

[numthreads(BRDF_GROUP_SIZE, BRDF_GROUP_SIZE, 1)]
void PreIntegrateBRDF(UINT3 id : SV_DispatchThreadID)
{
    if (id.x >= (UINT)g_TargetSize.x || id.y >= (UINT)g_TargetSize.y)
        return;

    float2 uv = (float2(id.xy) + 0.5f) * g_TargetSize.zw;
    float NoV = max(uv.x, 1e-4f);
    float roughness = max(uv.y, 0.001f);

    RWTexture2D<float2> outLUT = ResourceDescriptorHeap[g_BRDFLUTUAVIndex];
    outLUT[id.xy] = saturate(IntegrateBRDF(NoV, roughness));
}
