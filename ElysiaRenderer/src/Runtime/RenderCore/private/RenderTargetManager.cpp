#include "stdafx.h"
#include "../public/RenderTargetManager.h"

#include "../public/RenderTextureUtility.h"
#include "../public/RenderTexture.h"

namespace ElysiaRenderer
{
    using namespace ElysiaHelper;

    std::unique_ptr<RenderTargetManager> RenderTargetManager::m_instance;
    std::once_flag RenderTargetManager::m_initInstanceFlag;

    RenderTargetManager::RenderTargetManager() = default;
    RenderTargetManager::~RenderTargetManager() = default;

    void RenderTargetManager::Destory()
    {
        for (auto& RT : m_renderTextures)
        {
            if (RT.second)
            {
                RT.second->ShutDowm();
                RT.second.reset();
            }
        }
    }
    void RenderTargetManager::Init(ElysiaCore::DX12Device* pDevice)
    {
        assert(pDevice);
        m_pDevice = pDevice;
    }

    RenderTexture* RenderTargetManager::GetRenderTexture(const std::wstring& name) const
    {
        auto nameHash = xxh::GetHash(name);
        if (m_renderTextures.contains(nameHash))
        {
            return m_renderTextures.at(nameHash).get();
        }

        assert("not find target render texture");

        return nullptr;
    }
    RenderTexture* RenderTargetManager::GetRenderTexture(size_t nameHash) const
    {
        if (m_renderTextures.contains(nameHash))
        {
            return m_renderTextures.at(nameHash).get();
        }

        assert("not find target render texture");

        return nullptr;
    }

    void RenderTargetManager::ReleaseRT(std::unique_ptr<RenderTexture>& pRT)
    {
        if (!pRT)
            return;

        pRT->ShutDowm();
        pRT.reset();
    }

    void RenderTargetManager::DestroyRenderTexture(const std::wstring& name)
    {
        const auto nameHash = xxh::GetHash(name);
        auto it = m_renderTextures.find(nameHash);
        if (it == m_renderTextures.end())
            return;

        ReleaseRT(it->second);
        m_renderTextures.erase(it);
    }

    RenderTexture* RenderTargetManager::CreateRenderTexture(
        UINT64 width,
        UINT64 height,
        DXGI_FORMAT format,
        const std::wstring& name)
    {
        auto nameHash = xxh::GetHash(name);

        RenderTextureDesc desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = format;
        desc.Name = name;

        if (m_renderTextures.contains(nameHash))
        {
            auto RT = GetRenderTexture(nameHash);
            if (width == RT->GetWidth() && height == RT->GetHeight() && format == RT->GetFormat())
            {
                return RT;
            }
            else
            {
                ReleaseRT(m_renderTextures.at(nameHash));
                auto newRT = std::make_unique<RenderTexture>();
                newRT->Init(m_pDevice, desc);
                m_renderTextures[nameHash] = std::move(newRT);
            }
        }
        else
        {
            auto newRT = std::make_unique<RenderTexture>();
            newRT->Init(m_pDevice, desc);
            m_renderTextures.emplace(nameHash, std::move(newRT));
        }

        return m_renderTextures.at(nameHash).get();
    }

    RenderTexture* RenderTargetManager::CreateRenderTexture(
        UINT64 width,
        UINT64 height,
        DXGI_FORMAT format,
        bool isDepth,
        const std::wstring& name)
    {
        auto nameHash = xxh::GetHash(name);

        RenderTextureDesc desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = format;
        desc.Name = name;
        desc.IsDepth = isDepth;

        if (m_renderTextures.contains(nameHash))
        {
            auto RT = GetRenderTexture(nameHash);
            if (width == RT->GetWidth() && height == RT->GetHeight() && format == RT->GetFormat())
            {
                return RT;
            }
            else
            {
                ReleaseRT(m_renderTextures.at(nameHash));
                auto newRT = std::make_unique<RenderTexture>();
                newRT->Init(m_pDevice, desc);
                m_renderTextures[nameHash] = std::move(newRT);
            }
        }
        else
        {
            auto newRT = std::make_unique<RenderTexture>();
            newRT->Init(m_pDevice, desc);
            m_renderTextures.emplace(nameHash, std::move(newRT));
        }

        return m_renderTextures.at(nameHash).get();
    }

    RenderTexture* RenderTargetManager::CreateRWRenderTexture(
        UINT64 width,
        UINT64 height,
        DXGI_FORMAT format,
        bool enableRandomWrite,
        const std::wstring& name)
    {
        auto nameHash = xxh::GetHash(name);
        RenderTextureDesc desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = format;
        desc.Name = name;
        desc.EnableRandomWrite = enableRandomWrite;

        if (m_renderTextures.contains(nameHash))
        {
            auto RT = GetRenderTexture(nameHash);
            if (width == RT->GetWidth() && height == RT->GetHeight() && format == RT->GetFormat())
            {
                return RT;
            }
            else
            {
                ReleaseRT(m_renderTextures.at(nameHash));
                auto newRT = std::make_unique<RenderTexture>();
                newRT->Init(m_pDevice, desc);
                m_renderTextures[nameHash] = std::move(newRT);
            }
        }
        else
        {
            auto newRT = std::make_unique<RenderTexture>();
            newRT->Init(m_pDevice, desc);
            m_renderTextures.emplace(nameHash, std::move(newRT));
        }

        return m_renderTextures.at(nameHash).get();
    }

    RenderTexture* RenderTargetManager::CreateRWRenderTexture(
        UINT64 width,
        UINT64 height,
        DXGI_FORMAT format,
        bool enableRandomWrite,
        UINT16 mipmapCount,
        const std::wstring& name)
    {
        RenderTextureDesc desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = format;
        desc.Name = name;
        desc.EnableRandomWrite = enableRandomWrite;
        desc.MipmapLevels = mipmapCount;
        return CreateOrResizeRenderTexture(desc);
    }

    RenderTexture* RenderTargetManager::CreateRWCubeRenderTexture(
        UINT64 size,
        DXGI_FORMAT format,
        bool enableRandomWrite,
        UINT16 mipmapCount,
        const std::wstring& name)
    {
        RenderTextureDesc desc{};
        desc.Width = size;
        desc.Height = size;
        desc.Format = format;
        desc.Name = name;
        desc.EnableRandomWrite = enableRandomWrite;
        desc.Dimension = TextureDimension::Cube;
        desc.MipmapLevels = mipmapCount;
        return CreateOrResizeRenderTexture(desc);
    }

    RenderTexture* RenderTargetManager::CreateOrResizeRenderTexture(const RenderTextureDesc& desc)
    {
        auto nameHash = xxh::GetHash(desc.Name);
        const UINT16 expectedArraySize =
            desc.Dimension == TextureDimension::Cube ? 6 : static_cast<UINT16>(desc.ArraySize);

        if (m_renderTextures.contains(nameHash))
        {
            auto RT = GetRenderTexture(nameHash);
            const auto existingDesc = RT->GetResource()->GetDesc();
            if (desc.Width == RT->GetWidth() && desc.Height == RT->GetHeight() && desc.Format == RT->GetFormat() &&
                desc.MipmapLevels == existingDesc.MipLevels && expectedArraySize == existingDesc.DepthOrArraySize)
            {
                return RT;
            }
            else
            {
                ReleaseRT(m_renderTextures.at(nameHash));
                auto newRT = std::make_unique<RenderTexture>();
                newRT->Init(m_pDevice, desc);
                m_renderTextures[nameHash] = std::move(newRT);
            }
        }
        else
        {
            auto newRT = std::make_unique<RenderTexture>();
            newRT->Init(m_pDevice, desc);
            m_renderTextures.emplace(nameHash, std::move(newRT));
        }

        return m_renderTextures.at(nameHash).get();
    }

}