#pragma once
#include "src/Programs/public/Log.h"

namespace ElysiaRenderer
{
    using namespace ElysiaHelper;

    struct GIParameter
    {
        bool enableLine = false;
        bool bHideInactiveProbe = false;
        bool bTextureVisualization = false;
        bool followCamera = true;
        float lineWidth = 1.f;

        float normalBias = 0.1f;
        float viewBias = 0.3f;
        float blendWeight = 0.97f;
        float gamma = 5.f;
        float probeIrradianceThreshold = 0.2f;
        float probeBrightnessThreshold = 2.f;
        float farCascadeScale = 3.f;
        Vector3 probeSpacing = Vector3(2.f, 2.f, 2.f);
        Vector3 probeGroupOrigin = Vector3(0, 0, 0);
    };
    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(GIParameter,
                                                    enableLine,
                                                    followCamera,
                                                    lineWidth,
                                                    normalBias,
                                                    viewBias,
                                                    blendWeight,
                                                    gamma,
                                                    probeIrradianceThreshold,
                                                    probeBrightnessThreshold,
                                                    farCascadeScale,
                                                    probeSpacing,
                                                    probeGroupOrigin
        )

    void DebugDumpTLASInstances(
        const std::vector<D3D12_RAYTRACING_INSTANCE_DESC>& instanceDescs,
        const std::vector<std::string>& instanceNames);
}