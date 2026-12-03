#pragma once
#include <chrono>
#include <string>
#include <vector>

namespace ElysiaHelper
{
    struct TimeStamp
    {
        std::string m_label;
        float       m_microseconds = 0.0f;
    };

    // UE5-style per-frame CPU timing snapshot (all durations in microseconds).
    // Mirrors UE5 `stat unit` (Frame / Game / Draw / GPU / Wait&Present)
    // and breaks down Render Prepare and per-pass command recording.
    struct CPUFrameTiming
    {
        // Wall-clock frame interval (delta between consecutive frames)
        float frameUs = 0.0f;

        // GPU synchronization & swapchain present / VSync
        float beginFrameWaitUs = 0.0f;   // DX12Device::BeginFrame (fence wait) + CommandList Reset
        float endFramePresentUs = 0.0f;  // EndFrame + SwapChain::Present

        // UE5 "Game" bucket (pre-renderer update, input, viewport sync, scene list copy)
        float imguiNewFrameUs = 0.0f;    // ImGUI_NewFrame + SyncSceneViewportSize
        float sceneCopyUs = 0.0f;        // FrameContext renderList copy
        float gameUpdateUs = 0.0f;       // OnUpdate (input/camera) + BufferManager::Update

        // UE5 "Draw" -> Render Prepare (Renderer::OnRender CPU setup)
        float lightUpdateUs = 0.0f;      // LightManager::Update + shadow layout refresh
        float configSerializeUs = 0.0f;  // SerializeUserData / ConfigCache::SaveDiff
        float updateConstBufUs = 0.0f;   // OnUpdateConstantBuffer
        float gpuTimerReadbackUs = 0.0f; // GPUTimestamps::OnBeginFrame

        // UE5 "Draw" -> Command list recording per pass + submit
        float recordPassesTotalUs = 0.0f;
        float submitCmdListUs = 0.0f;    // DX12Device::SubmitContextWork
        std::vector<TimeStamp> passRecordUs;

        float GetGameTotalUs() const noexcept
        {
            return imguiNewFrameUs + sceneCopyUs + gameUpdateUs;
        }

        float GetRenderPrepareTotalUs() const noexcept
        {
            return lightUpdateUs + configSerializeUs + updateConstBufUs + gpuTimerReadbackUs;
        }

        float GetDrawTotalUs() const noexcept
        {
            return GetRenderPrepareTotalUs() + recordPassesTotalUs + submitCmdListUs;
        }

        float GetActiveCPUTotalUs() const noexcept
        {
            return GetGameTotalUs() + GetDrawTotalUs();
        }

        float GetWaitAndPresentTotalUs() const noexcept
        {
            return beginFrameWaitUs + endFramePresentUs;
        }

        void ResetForFrame()
        {
            frameUs = 0.0f;
            beginFrameWaitUs = 0.0f;
            endFramePresentUs = 0.0f;
            imguiNewFrameUs = 0.0f;
            sceneCopyUs = 0.0f;
            gameUpdateUs = 0.0f;
            lightUpdateUs = 0.0f;
            configSerializeUs = 0.0f;
            updateConstBufUs = 0.0f;
            gpuTimerReadbackUs = 0.0f;
            recordPassesTotalUs = 0.0f;
            submitCmdListUs = 0.0f;
            passRecordUs.clear();
        }
    };

    inline double QueryTimeMicroseconds() noexcept
    {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        return std::chrono::duration<double, std::micro>(now).count();
    }

    struct ScopedCPUTimer
    {
        float& targetUs;
        double startUs;

        explicit ScopedCPUTimer(float& outUs) noexcept
            : targetUs(outUs), startUs(QueryTimeMicroseconds())
        {
        }

        ~ScopedCPUTimer() noexcept
        {
            targetUs += static_cast<float>(QueryTimeMicroseconds() - startUs);
        }
    };
}
