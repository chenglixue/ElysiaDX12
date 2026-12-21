#include "private\ShadingCommon.hlsl"
#include "private\DDGICommon.hlsli"

#pragma Vertex VS
#pragma Pixel PS

#pragma Rasterizer NoCullNoMS
#pragma Blend Disabled
#pragma Depth Disabled

cbuffer PassConstant : register(b0, perPassSpace)
{
    UINT g_IrradianceTexIndex;
    UINT g_AABBInstanceDatasIndex;
    UINT g_DebugMode;

    Vector4 screenSize;
    Vector4 g_TargetSize;
    Matrix viewMatrix;
    Matrix viewMatrix_I;
    Matrix projMatrix;
    Matrix projMatrix_I;
    Matrix viewProjMatrix;
    Matrix viewProjMatrix_I;

    Vector4 g_GridOrigin;
    Vector4 g_GridSpacing;
    Vector4 g_GridDimensions;
    Vector4 g_ProbeScrollOffsets;
    float g_ProbeRadius;
    float4 g_RandomRotation;
    UINT g_RayDataBufferIndex;
    UINT g_GIDataBufferIndex;
    UINT g_ProbeOffsetsIndex;
    UINT g_ProbeStatesIndex;
    UINT g_ProbeOffsetIndexTexIndex;
    UINT g_ProbeRelocationLUTBufferIndex;
    UINT g_CascadeDataBufferIndex;
    bool g_IsEnableGILine;
    bool g_bHideInactiveProbe;
    float g_DebugLineScale;
    UINT g_TargetTexIndex;
    UINT g_MipmapLevel;
    // xy = panel origin in target pixels, zw = panel size in pixels
    Vector4 g_ShadowMapInset;
    UINT g_SSSRHIZValidate;
}

struct AABBInstanceData
{
    Vector3 Min;
    float pad0;

    Vector3 Max;
    float pad1;

    Vector4 Color;
};

GIData Elysia_DDGI_LoadRayData(uint readIndex)
{
    RWStructuredBuffer<GIData> GIDatas = ResourceDescriptorHeap[g_GIDataBufferIndex];
    return GIDatas[readIndex];
}

#define DEBUG_NONE 0
#define DEBUG_AO 1
#define DEBUG_GIPROBE 2
#define DEBUG_NORMAL 3
#define DEBUG_AABB 4
#define DEBUG_BLOOM 5
#define DEBUG_VELOCITY 6
#define DEBUG_GI 7
#define DEBUG_SHADOW_MASK 8
#define DEBUG_ALBEDO 9
#define DEBUG_EMISSION 10
#define DEBUG_METALLIC 11
#define DEBUG_ROUGHNESS 12
// Shadow map depth, rendered from the light's point of view
#define DEBUG_SHADOW_MAP 13
#define DEBUG_SPECULAR 14
#define DEBUG_WORLD_TANGENT 15
#define DEBUG_SCENE_DEPTH 16
#define DEBUG_OPACITY 17
#define DEBUG_PRE_TONEMAP_HDR 18
#define DEBUG_POST_TONEMAP_HDR 19
#define DEBUG_LIGHTING_ONLY 20
#define DEBUG_SHADING_MODEL 21
#define DEBUG_SSSR_HIZ 23
#define DEBUG_SSSR_TILE_CLASSIFY 24
#define DEBUG_SSSR_INTERSECTION 26
#define DEBUG_VSM_VISUALIZE 27

struct VSInput
{
    float3 positionOS : POSITION;
};

struct PSInput
{
    float4 positionCS : SV_POSITION;
    float3 positionWS : WORLD_POSITION;
    float3 probeCenterWS : TEXCOORD0;
    float2 uv : TEXCOORD1;
    float4 color : COLOR;
    float3 normalWS : TEXCOORD2;
    uint instanceID : SV_InstanceID;
};

struct PSOutput
{
    float4 target0 : SV_TARGET0;
};

PSInput VS(VSInput i, UINT vertexID : SV_VertexID, uint instanceID : SV_InstanceID)
{
    PSInput o = (PSInput)0;

    switch (g_DebugMode)
    {
    case DEBUG_GIPROBE:
    {
        if (g_IsEnableGILine)
        {
            uint totalVerticesPerProbe = RAYS_PER_PROBE * 2;
            uint probeIdx = vertexID / totalVerticesPerProbe;
            uint rayInProbeIdx = (vertexID / 2) % RAYS_PER_PROBE;
            uint isEndPoint = vertexID % 2; // 0 为起点，1 为终点

            uint cascadeIndex = 0;
            uint localProbeIdx = 0;
            DDGIDecodeProbeIndex(probeIdx, cascadeIndex, localProbeIdx);
            DDGICascadeData cascade = DDGILoadCascade(g_CascadeDataBufferIndex, cascadeIndex);
            int3 probeScrollOffsets = int3(round(cascade.ScrollOffsets.xyz));

            StructuredBuffer<float3> probeOffsetBuffer = ResourceDescriptorHeap[g_ProbeOffsetsIndex];
            float3 probeOffset = probeOffsetBuffer[probeIdx];
            float3 probeWorldPos = DDGIGetProbeWorldPosition(localProbeIdx,
                                                             cascade.GridOrigin.xyz,
                                                             cascade.GridSpacing.xyz,
                                                             g_GridDimensions.xyz,
                                                             probeScrollOffsets) + probeOffset;

            StructuredBuffer<GIData> GIDataBuffer = ResourceDescriptorHeap[g_GIDataBufferIndex];
            uint rayDataIdx = probeIdx * RAYS_PER_PROBE + rayInProbeIdx;
            GIData data = GIDataBuffer[rayDataIdx];
            float3 dir = DDGIGetProbeRayDir(rayInProbeIdx, RAYS_PER_PROBE, g_RandomRotation);

            float3 finalPos = probeWorldPos;
            float3 finalColor = data.Irradiance;

            if (isEndPoint)
            {
                float actualDist = abs(data.Distance);
                finalPos += dir * actualDist * g_DebugLineScale;

                if (data.Distance < 0.0f)
                {
                    finalColor = float3(1.0f, 0.0f, 0.0f);
                }
            }
            else
            {
                finalColor *= 0.2f;
            }
            o.positionCS = mul(float4(finalPos, 1.0f), viewProjMatrix);
            o.color.rgb = finalColor * 5;
            return o;
        }
        else
        {
            o.instanceID = instanceID;
            StructuredBuffer<float3> probeOffsetBuffer = ResourceDescriptorHeap[g_ProbeOffsetsIndex];

            UINT probeIdx = instanceID;
            uint cascadeIndex = 0;
            uint localProbeIdx = 0;
            DDGIDecodeProbeIndex(probeIdx, cascadeIndex, localProbeIdx);
            DDGICascadeData cascade = DDGILoadCascade(g_CascadeDataBufferIndex, cascadeIndex);
            int3 probeScrollOffsets = int3(round(cascade.ScrollOffsets.xyz));
            float3 probeOffset = probeOffsetBuffer[probeIdx];

            o.probeCenterWS = DDGIGetProbeWorldPosition(localProbeIdx,
                                                        cascade.GridOrigin.xyz,
                                                        cascade.GridSpacing.xyz,
                                                        g_GridDimensions.xyz,
                                                        probeScrollOffsets) + probeOffset;

            float radius = (cascadeIndex == 0) ? g_ProbeRadius : (g_ProbeRadius * 1.8f);
            o.positionWS = i.positionOS * radius + o.probeCenterWS;

            o.positionCS = mul(float4(o.positionWS, 1.f), viewProjMatrix);

            float3 normalOS = i.positionOS;
            o.normalWS = normalize(normalOS);

            if (g_bHideInactiveProbe)
            {
                StructuredBuffer<UINT> ProbeStatesBuffer = ResourceDescriptorHeap[g_ProbeStatesIndex];
                if (ProbeStatesBuffer[probeIdx] == PROBE_STATE_INACTIVE)
                {
                    o.positionCS = float4(0.0f, 0.0f, 0.0f, 0.0f);
                    return o;
                }
            }

        }

        break;
    }
    case DEBUG_AABB:
    {
        StructuredBuffer<AABBInstanceData> AABBDatas = ResourceDescriptorHeap[
            g_AABBInstanceDatasIndex];
        AABBInstanceData AABBData = AABBDatas[instanceID];
        float3 size = AABBData.Max - AABBData.Min;
        float3 center = (AABBData.Max + AABBData.Min) * 0.5f;

        o.positionWS = (i.positionOS * 0.5f) * size + center;
        o.positionCS = mul(float4(o.positionWS, 1.0f), viewProjMatrix);
        o.color = AABBData.Color;
        break;
    }
    case DEBUG_NONE:
    case DEBUG_BLOOM:
    case DEBUG_AO:
    case DEBUG_VELOCITY:
    case DEBUG_GI:
    case DEBUG_SHADOW_MASK:
    case DEBUG_SHADOW_MAP:
    case DEBUG_ALBEDO:
    case DEBUG_EMISSION:
    case DEBUG_METALLIC:
    case DEBUG_ROUGHNESS:
    case DEBUG_NORMAL:
    case DEBUG_SPECULAR:
    case DEBUG_WORLD_TANGENT:
    case DEBUG_SCENE_DEPTH:
    case DEBUG_OPACITY:
    case DEBUG_PRE_TONEMAP_HDR:
    case DEBUG_POST_TONEMAP_HDR:
    case DEBUG_LIGHTING_ONLY:
    case DEBUG_SHADING_MODEL:
    case DEBUG_SSSR_HIZ:
    case DEBUG_SSSR_TILE_CLASSIFY:
    case DEBUG_VSM_VISUALIZE:
    case DEBUG_SSSR_INTERSECTION:
    case 22: // DebugMode::Wireframe. The pass does not draw this mode.
        o.uv = float2((vertexID << 1) & 2, vertexID & 2);
        o.positionCS = float4(o.uv.x * 2.0f - 1.0f, 1.0f - o.uv.y * 2.0f, 0.0f, 1.0f);

    }

    return o;
}

PSOutput PS(PSInput i)
{
    PSOutput o = (PSOutput)0;
    float2 screenUV = (i.positionCS.xy + 0.5f) * screenSize.zw;
    screenUV = i.uv;

    switch (g_DebugMode)
    {
    case DEBUG_BLOOM:
    {
        float3 bloomColor = SampleTexture2D(g_TargetTexIndex, screenUV, ClampLinearSampler);
        o.target0.rgb = bloomColor;
        break;
    }
    case DEBUG_AO:
    {
        float AO = SampleTexture2D(g_AOIndex, screenUV, ClampLinearSampler);
        o.target0 = AO;
        break;
    }
    case DEBUG_NORMAL:
    {
        float3 normal = SampleNormalWS(screenUV);
        o.target0 = float4(normal, 1.f);
        break;
    }
    case DEBUG_AABB:
    {
        o.target0 = i.color;
        break;
    }
    case DEBUG_VELOCITY:
    {
        float2 velocity = SampleTexture2D(GBuffer5Index, screenUV, ClampPointSampler).rg;
        o.target0 = float4(velocity, 0.f, 1.f);
        break;
    }
    case DEBUG_EMISSION:
    {
        float4 emission = SampleTexture2D(GBuffer4Index, screenUV, ClampPointSampler);
        o.target0 = emission;
        break;
    }
    case DEBUG_ALBEDO:
    {
        float4 albedo = SampleTexture2D(GBuffer0Index, screenUV, ClampPointSampler);
        o.target0 = albedo;
        break;
    }
    case DEBUG_ROUGHNESS:
    {
        float4 albedo = SampleTexture2D(GBuffer1Index, screenUV, ClampPointSampler);
        o.target0 = albedo.b;
        break;
    }
    case DEBUG_METALLIC:
    {
        float4 albedo = SampleTexture2D(GBuffer1Index, screenUV, ClampPointSampler);
        o.target0 = albedo.r;
        break;
    }
    case DEBUG_SPECULAR:
    {
        float specular = SampleTexture2D(GBuffer1Index, screenUV, ClampPointSampler).g;
        o.target0 = specular;
        break;
    }
    case DEBUG_WORLD_TANGENT:
    {
        float3 tangent = SampleTangentWS(screenUV, ClampPointSampler);
        o.target0 = float4(tangent, 1.f);
        break;
    }
    case DEBUG_SCENE_DEPTH:
    {
        // Reversed-Z device depth is near-white; show linear eye depth so structure reads.
        float rawDepth = SampleTexture2D(OpaqueDepthIndex, screenUV, ClampPointSampler).r;
        float LinearDepth01 = Linear01Depth(rawDepth, g_ZBufferParams);
        float3 viewPos = ComputeViewSpacePosition(screenUV, rawDepth, projMatrix_I);
        float eyeDepth = abs(viewPos.z);
        float vis = eyeDepth / (eyeDepth + 100.0f);
        o.target0 = LinearDepth01;
        break;
    }
    case DEBUG_OPACITY:
    {
        float opacity = SampleTexture2D(GBuffer4Index, screenUV, ClampPointSampler).a;
        o.target0 = opacity;
        break;
    }
    case DEBUG_PRE_TONEMAP_HDR:
    case DEBUG_POST_TONEMAP_HDR:
    {
        float3 hdr = SampleTexture2D(g_TargetTexIndex, screenUV, ClampLinearSampler);
        o.target0 = float4(hdr, 1.f);
        break;
    }
    case DEBUG_SHADING_MODEL:
    {
        float packed = SampleTexture2D(GBuffer0Index, screenUV, ClampPointSampler).a;
        uint shadingModelID = DecodeMaterialFlags(packed);
        o.target0 = float4(GetShadingModelColor(shadingModelID), 1.f);
        break;
    }
    case DEBUG_GIPROBE:
    {
        float4 result = 0.f;
        if (g_IsEnableGILine)
        {
            result.rgb = i.color;
        }
        else
        {
            float3 N = normalize(i.normalWS); // 这里的 N 决定了当前像素“看向”哪个方向
            float3 finalRadiance = 0.0f;
            float totalWeight = 0.0f;

            for (uint r = 0; r < RAYS_PER_PROBE; r ++)
            {
                // 1. 恢复该射线的发射方向
                float3 rayDir = DDGIGetProbeRayDir(r, RAYS_PER_PROBE, 0);

                // 2. 计算权重：使用高次幂（如 16 或 32）来获取清晰的细节
                float weight = max(0.0f, dot(N, rayDir));
                weight = pow(weight, 16.0f);

                // 3. 加权累加辐射度
                GIData giData = Elysia_DDGI_LoadRayData(i.instanceID * RAYS_PER_PROBE + r);

                // 排除 Miss 的射线（Distance=10000），防止球体变黑
                if (giData.Distance > 10000.f)
                {
                    finalRadiance += giData.Irradiance * weight;
                    totalWeight += weight;
                }
            }

            // 4. 归一化并输出颜色
            float3 color = (totalWeight > 0.0f)
                               ? (finalRadiance / totalWeight)
                               : float3(0.1f, 0.1f, 0.1f);
            StructuredBuffer<UINT> states = ResourceDescriptorHeap[g_ProbeStatesIndex];
            result.rgb = color;
        }

        o.target0 = result;
        break;
    }
    case DEBUG_SHADOW_MASK:
    {
        float shadowMask = SampleTexture2D(g_TargetTexIndex, screenUV, ClampPointSampler);
        o.target0.rgb = shadowMask;
        break;
    }
    case DEBUG_SHADOW_MAP:
    {
        // Drawn as an overlay panel in the corner of the viewport. positionCS is in
        // target pixels, so remap it into the panel rect to sample the whole map.
        // Raw shadow depth is near 0 close to the light, so it is inverted to make
        // the depth structure readable.
        float2 insetSize = max(g_ShadowMapInset.zw, float2(1.0f, 1.0f));
        float2 insetUV = (i.positionCS.xy - g_ShadowMapInset.xy) / insetSize;

        float shadowDepth = SampleTexture2D(g_TargetTexIndex, insetUV, ClampPointSampler);
        float value = saturate(1.0f - shadowDepth);

        // Thin dark border so the panel reads as an overlay on top of the scene.
        float2 distanceToEdge = min(insetUV, 1.0f - insetUV) * insetSize;
        float border = (distanceToEdge.x < 1.5f || distanceToEdge.y < 1.5f) ? 0.0f : 1.0f;
        o.target0.rgb = float3(value, value, value) * border;
        break;
    }
    case DEBUG_SSSR_HIZ:
    {
        Texture2D<float> hiz = ResourceDescriptorHeap[g_TargetTexIndex];
        uint fullWidth, fullHeight, mipCount;
        hiz.GetDimensions(0, fullWidth, fullHeight, mipCount);
        if (g_MipmapLevel >= mipCount || fullWidth == 0 || fullHeight == 0)
        {
            o.target0 = float4(1, 0, 1, 1);
            break;
        }

        uint mipWidth, mipHeight, levelCount;
        hiz.GetDimensions(g_MipmapLevel, mipWidth, mipHeight, levelCount);
        uint2 texel = min(uint2(i.uv * float2(mipWidth, mipHeight)), uint2(mipWidth - 1, mipHeight - 1));
        float depth = hiz.Load(int3(texel, g_MipmapLevel));
        depth = Linear01Depth(depth, g_ZBufferParams);

        if (g_SSSRHIZValidate == 0)
        {
            o.target0 = float4(depth.xxx, 1);
            break;
        }

        float expected = depth;
        if (g_MipmapLevel == 0)
        {
            expected = LoadTexture2D(OpaqueDepthIndex, int2(texel)).r;
        }
        else
        {
            uint parentWidth, parentHeight, parentLevels;
            hiz.GetDimensions(g_MipmapLevel - 1, parentWidth, parentHeight, parentLevels);
            uint2 parentMax = uint2(parentWidth, parentHeight) - 1;
            uint2 parentBase = texel * 2;
            float d00 = hiz.Load(int3(min(parentBase, parentMax), g_MipmapLevel - 1));
            float d10 = hiz.Load(int3(min(parentBase + uint2(1, 0), parentMax), g_MipmapLevel - 1));
            float d01 = hiz.Load(int3(min(parentBase + uint2(0, 1), parentMax), g_MipmapLevel - 1));
            float d11 = hiz.Load(int3(min(parentBase + uint2(1, 1), parentMax), g_MipmapLevel - 1));
            expected = min(min(d00, d10), min(d01, d11));
        }

        float error = depth - expected;
        if (abs(error) <= 1e-5)
            o.target0 = float4(0, 1, 0, 1);
        else if (error > 0)
            o.target0 = float4(1, 0, 0, 1);
        else
            o.target0 = float4(0, 0, 1, 1);
        break;
    }
    case DEBUG_SSSR_TILE_CLASSIFY:
    {
        // Colors are authored in CS_TileClassify (Classification / CopyFlags views).
        o.target0 = float4(SampleTexture2D(g_TargetTexIndex, i.uv, ClampPointSampler).rgb, 1);
        break;
    }
    case DEBUG_VSM_VISUALIZE:
    {
        float2 sampleUV = clamp(i.uv * g_TargetSize.xy,
                                0.5f * g_TargetSize.zw,
                                max(g_TargetSize.xy - 0.5f * g_TargetSize.zw, 0.5f * g_TargetSize.zw));
        o.target0 = float4(SampleTexture2D(g_TargetTexIndex, sampleUV, ClampPointSampler).rgb, 1);
        break;
    }
    case DEBUG_SSSR_INTERSECTION:
    {
        // RGB holds the latest SSSR radiance (raw intersection or denoised output);
        // alpha stores ray length (from Intersect) or 1.0 (from ResolveTemporal).
        float4 reflection = SampleTexture2D(g_TargetTexIndex, i.uv, ClampPointSampler);
        float3 color = max(reflection.rgb, 0.0f);
        o.target0 = float4(color, 1);
        break;
    }
    }

    o.target0.a = 1;
    return o;
}
