#include "stdafx.h"
#include "../public/GPUTimestamps.h"

#include "Programs/public/Helper.h"
#include "Runtime/Core/public/DX12Device.h"

namespace ElysiaHelper
{
    void GPUTimestamps::OnCreate(ElysiaCore::DX12Device *pDevice, uint32_t numberOfBackBuffers)
    {
        m_NumberOfBackBuffers = numberOfBackBuffers;

        D3D12_QUERY_HEAP_DESC queryHeapDesc = {};
        queryHeapDesc.Count = MaxValuesPerFrame * numberOfBackBuffers;
        queryHeapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        queryHeapDesc.NodeMask = 0;
        ThrowIfFailed(pDevice->GetDevice()->CreateQueryHeap(&queryHeapDesc, IID_PPV_ARGS(&m_pQueryHeap)));

        auto heapProperties = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        auto desc = CD3DX12_RESOURCE_DESC::Buffer(sizeof(uint64_t) * numberOfBackBuffers * MaxValuesPerFrame);
        ThrowIfFailed(
            pDevice->GetDevice()->CreateCommittedResource(
                &heapProperties,
                D3D12_HEAP_FLAG_NONE,
                &desc,
                D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr,
                IID_PPV_ARGS(&m_pBuffer))
        );
        SetName(m_pBuffer, "GPUTimestamps::m_pBuffer");
    }

    void GPUTimestamps::OnDestroy()
    {
        m_pBuffer->Release();

        m_pQueryHeap->Release();
    }

    void GPUTimestamps::GetTimeStamp(ID3D12GraphicsCommandList *pCommandList, const char *label)
    {
        uint32_t numMeasurements = (uint32_t)m_labels[m_frame].size();
        if (numMeasurements >= MaxValuesPerFrame)
            return;
        pCommandList->EndQuery(m_pQueryHeap, D3D12_QUERY_TYPE_TIMESTAMP, m_frame*MaxValuesPerFrame + numMeasurements);
        m_labels[m_frame].push_back(label);
    }

    void GPUTimestamps::GetTimeStampUser(const TimeStamp& ts)
    {
        m_cpuTimeStamps[m_frame].push_back(ts);
    }

    void GPUTimestamps::CollectTimings(ID3D12GraphicsCommandList *pCommandList)
    {
        uint32_t numMeasurements = (uint32_t)m_labels[m_frame].size();

        pCommandList->ResolveQueryData(m_pQueryHeap, D3D12_QUERY_TYPE_TIMESTAMP, m_frame*MaxValuesPerFrame, numMeasurements, m_pBuffer, m_frame * MaxValuesPerFrame* sizeof(UINT64));
    }

    void GPUTimestamps::OnBeginFrame(UINT64 gpuTicksPerSecond, std::vector<TimeStamp> *pTimestamps)
    {
        std::vector<TimeStamp> &cpuTimeStamps = m_cpuTimeStamps[m_frame];
        std::vector<std::string> &gpuLabels = m_labels[m_frame];

        pTimestamps->clear();
        pTimestamps->reserve(gpuLabels.size());

        // Output only GPU pass intervals; CPU timings live in CPUFrameTiming and
        // Total GPU Time is tracked separately in m_totalGPUTimeUs so it never
        // leaks into per-pass categories (e.g. "Uncategorized" / "Other").
        uint32_t numMeasurements = (uint32_t)gpuLabels.size();
        if (numMeasurements > 0)
        {
            double microsecondsPerTick = 1000000.0 / (double)gpuTicksPerSecond;

            uint32_t ini = MaxValuesPerFrame * m_frame;
            uint32_t fin = MaxValuesPerFrame * (m_frame + 1);

            CD3DX12_RANGE readRange(ini * sizeof(UINT64), fin * sizeof(UINT64));
            UINT64 *pTimingsBuffer = NULL;
            ThrowIfFailed(m_pBuffer->Map(0, &readRange, reinterpret_cast<void**>(&pTimingsBuffer)));

            UINT64 *pTimingsInTicks = &pTimingsBuffer[ini];

            for (uint32_t i = 1; i < numMeasurements; i++)
            {
                const UINT64 deltaTicks = (pTimingsInTicks[i] >= pTimingsInTicks[i - 1])
                                              ? (pTimingsInTicks[i] - pTimingsInTicks[i - 1])
                                              : 0ull;
                TimeStamp ts = { gpuLabels[i], float(microsecondsPerTick * (double)deltaTicks) };
                pTimestamps->push_back(ts);
            }

            // Store total GPU frame time separately so it is never mixed into per-pass categories.
            const UINT64 totalTicks = (pTimingsInTicks[numMeasurements - 1] >= pTimingsInTicks[0])
                                          ? (pTimingsInTicks[numMeasurements - 1] - pTimingsInTicks[0])
                                          : 0ull;
            m_totalGPUTimeUs = float(microsecondsPerTick * (double)totalTicks);

            CD3DX12_RANGE writtenRange(0, 0);
            m_pBuffer->Unmap(0, &writtenRange);
        }
        else
        {
            m_totalGPUTimeUs = 0.0f;
        }

        // we always need to clear these ones
        cpuTimeStamps.clear();
        gpuLabels.clear();
    }

    void GPUTimestamps::OnEndFrame()
    {
        m_frame = (m_frame + 1) % m_NumberOfBackBuffers;
    }
}
