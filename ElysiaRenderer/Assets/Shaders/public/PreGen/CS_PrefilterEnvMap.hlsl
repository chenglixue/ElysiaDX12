#include "private\Common.hlsl"
#include "private\BRDF.hlsl"
#include "private\MonteCarlo.hlsl"

#define ENV_FILTER_GROUP_SIZE 8

cbuffer PassConstant : register(b0, perPassSpace)
{
    float4 g_TargetSize;
    float g_Roughness;
    UINT g_PrefilteredEnvMipUAVIndex;
    UINT g_SourceEnvTexIndex;
}

float3 GetPrefilterCubeFaceDirection(float2 uv, UINT face)
{
    float3 dir = 0.0f;

    switch (face)
    {
    case 0: // +X
        dir.x = 1.0f;
        dir.yz = uv.yx * -2.0f + 1.0f;
        break;
    case 1: // -X
        dir.x = -1.0f;
        dir.y = uv.y * -2.0f + 1.0f;
        dir.z = uv.x * 2.0f - 1.0f;
        break;
    case 2: // +Y
        dir.xz = uv * 2.0f - 1.0f;
        dir.y = 1.0f;
        break;
    case 3: // -Y
        dir.x = uv.x * 2.0f - 1.0f;
        dir.z = uv.y * -2.0f + 1.0f;
        dir.y = -1.0f;
        break;
    case 4: // +Z
        dir.x = uv.x * 2.0f - 1.0f;
        dir.y = uv.y * -2.0f + 1.0f;
        dir.z = 1.0f;
        break;
    case 5: // -Z
        dir.xy = uv * -2.0f + 1.0f;
        dir.z = -1.0f;
        break;
    }

    return normalize(dir);
}

[numthreads(ENV_FILTER_GROUP_SIZE, ENV_FILTER_GROUP_SIZE, 1)]
void PrefilterEnvMap(UINT3 id : SV_DispatchThreadID)
{
    if (id.x >= (UINT)g_TargetSize.x || id.y >= (UINT)g_TargetSize.y || id.z >= 6u)
        return;

    float2 uv = (float2(id.xy) + 0.5f) * g_TargetSize.zw;
    float3 N = GetPrefilterCubeFaceDirection(uv, id.z);
    float3 R = N;
    float3 V = R;

    RWTexture2DArray<float4> outCubeMip = ResourceDescriptorHeap[g_PrefilteredEnvMipUAVIndex];

    if (g_Roughness <= 1e-4f)
    {
        float3 envSample = SampleTextureCube_LOD(g_SourceEnvTexIndex, N, ClampLinearSampler, 0.0f).rgb;
        outCubeMip[uint3(id.xy, id.z)] = float4(max(envSample, 0.0f), 1.0f);
        return;
    }

    TextureCube<float4> srcEnv = ResourceDescriptorHeap[g_SourceEnvTexIndex];
    SamplerState linearSampler = SamplerDescriptorHeap[ClampLinearSampler];

    uint srcW = 1u, srcH = 1u, srcMips = 1u;
    srcEnv.GetDimensions(0, srcW, srcH, srcMips);
    float resolution = float(max(srcW, 1u));
    float saTexel = 4.0f * PI / (6.0f * resolution * resolution);

    float a = max(g_Roughness, 0.001f);
    a *= a;
    float a2 = a * a;

    float3 prefilteredColor = 0.0f;
    float totalWeight = 0.0f;

    const UINT numSamples = 128u;
    for (UINT i = 0u; i < numSamples; ++i)
    {
        float2 E = Hammersley(i, numSamples, uint2(0u, 0u));
        float3 H = TangentToWorld(ImportanceSampleGGX(E, a2).xyz, N);
        float3 L = normalize(2.0f * dot(V, H) * H - V);

        float NoL = saturate(dot(N, L));
        if (NoL > 0.0f)
        {
            float NoH = saturate(dot(N, H));
            float VoH = saturate(dot(V, H));
            float D = D_GGX(a2, NoH);
            float pdf = max(D * NoH / max(4.0f * VoH, 1e-6f), 1e-6f);
            float saSample = 1.0f / (float(numSamples) * pdf);
            float mipLevel = srcMips > 1u ? max(0.5f * log2(saSample / saTexel), 0.0f) : 0.0f;

            prefilteredColor += max(srcEnv.SampleLevel(linearSampler, L, mipLevel).rgb, 0.0f) * NoL;
            totalWeight += NoL;
        }
    }

    float3 result = totalWeight > 0.0f
                        ? (prefilteredColor / totalWeight)
                        : SampleTextureCube_LOD(g_SourceEnvTexIndex, N, ClampLinearSampler, 0.0f).rgb;
    outCubeMip[uint3(id.xy, id.z)] = float4(result, 1.0f);
}
