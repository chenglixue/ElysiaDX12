#include "stdafx.h"

#include "../public/ConfigCache.h"
#include "../public/UserData.h"

#include "Programs/public/Hash.h"
#include "Programs/public/Helper.h"
#include "Programs/public/Log.h"

#include <shellapi.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace ElysiaRenderer
{
    namespace
    {
        std::string Trim(std::string text)
        {
            auto isSpace = [](unsigned char c)
            {
                return std::isspace(c) != 0;
            };
            while (!text.empty() && isSpace(static_cast<unsigned char>(text.front())))
                text.erase(text.begin());
            while (!text.empty() && isSpace(static_cast<unsigned char>(text.back())))
                text.pop_back();
            return text;
        }

        std::string Lower(std::string text)
        {
            for (char& c : text)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return text;
        }

        std::string MakeKey(const std::string& section, const std::string& name)
        {
            return Lower(section) + "/" + Lower(name);
        }

        std::filesystem::path ExeDirectory()
        {
            WCHAR path[512] = {};
            ElysiaHelper::GetAssetsPath(path, _countof(path));
            return std::filesystem::path(path);
        }

        std::string WideToUtf8(const std::wstring& text)
        {
            if (text.empty())
                return {};
            int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
            if (size <= 1)
                return {};
            std::string out(static_cast<size_t>(size - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, out.data(), size, nullptr, nullptr);
            return out;
        }

        std::wstring Utf8ToWide(const std::string& text)
        {
            if (text.empty())
                return {};
            int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
            if (size <= 1)
                return {};
            std::wstring out(static_cast<size_t>(size - 1), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), size);
            return out;
        }

        std::string FormatFloat(float value)
        {
            char buf[64] = {};
            snprintf(buf, sizeof(buf), "%.9g", value);
            return buf;
        }

        std::string FormatVector3(const Vector3& value)
        {
            return "(X=" + FormatFloat(value.x) + ",Y=" + FormatFloat(value.y) + ",Z=" + FormatFloat(value.z) + ")";
        }

        bool ParseBool(const std::string& text, bool& out)
        {
            const std::string lower = Lower(text);
            if (lower == "true" || lower == "1" || lower == "yes")
            {
                out = true;
                return true;
            }
            if (lower == "false" || lower == "0" || lower == "no")
            {
                out = false;
                return true;
            }
            return false;
        }

        bool ParseFloat(const std::string& text, float& out)
        {
            char* end = nullptr;
            const float value = std::strtof(text.c_str(), &end);
            if (end == text.c_str())
                return false;
            out = value;
            return true;
        }

        bool ParseCurveKeys(const std::string& text,
                            std::vector<AutoExposureCompensationCurveKey>& out)
        {
            out.clear();
            size_t start = 0;
            while (start <= text.size())
            {
                const size_t semi = text.find(';', start);
                const std::string token = Trim(text.substr(
                    start,
                    semi == std::string::npos ? std::string::npos : semi - start));
                start = semi == std::string::npos ? text.size() + 1 : semi + 1;
                if (token.empty())
                    continue;

                const size_t comma = token.find(',');
                if (comma == std::string::npos)
                    return false;

                AutoExposureCompensationCurveKey key;
                if (!ParseFloat(token.substr(0, comma), key.ev100) ||
                    !ParseFloat(Trim(token.substr(comma + 1)), key.bias))
                    return false;
                if (static_cast<int>(out.size()) >= kAutoExposureCompensationCurveMaxKeys)
                    break;
                out.push_back(key);
            }
            return true;
        }

        std::string FormatCurveKeys(const std::vector<AutoExposureCompensationCurveKey>& keys)
        {
            std::string text;
            for (size_t i = 0; i < keys.size(); ++i)
            {
                if (i != 0)
                    text += ';';
                text += FormatFloat(keys[i].ev100);
                text += ',';
                text += FormatFloat(keys[i].bias);
            }
            return text;
        }

        bool ParseInt(const std::string& text, int& out)
        {
            char* end = nullptr;
            const long value = std::strtol(text.c_str(), &end, 10);
            if (end == text.c_str())
                return false;
            out = static_cast<int>(value);
            return true;
        }

        bool Component(const std::string& text, char axis, float& out)
        {
            const std::string lower = Lower(text);
            const std::string token = std::string(1, static_cast<char>(std::tolower(static_cast<unsigned char>(axis))))
                                      + "=";
            const size_t pos = lower.find(token);
            if (pos == std::string::npos)
                return false;
            return ParseFloat(text.substr(pos + token.size()), out);
        }

        bool ParseVector3(const std::string& text, Vector3& out)
        {
            Vector3 value = out;
            if (!Component(text, 'X', value.x) || !Component(text, 'Y', value.y) || !Component(text, 'Z', value.z))
                return false;
            out = value;
            return true;
        }

        template <typename Enum>
        struct EnumName
        {
            Enum value;
            const char* name;
        };

        template <typename Enum, size_t Count>
        bool ParseEnum(const std::string& text, const EnumName<Enum> (&table)[Count], Enum& out)
        {
            for (const auto& entry : table)
            {
                if (_stricmp(text.c_str(), entry.name) == 0)
                {
                    out = entry.value;
                    return true;
                }
            }
            return false;
        }

        template <typename Enum, size_t Count>
        const char* NameOf(Enum value, const EnumName<Enum> (&table)[Count])
        {
            for (const auto& entry : table)
            {
                if (entry.value == value)
                    return entry.name;
            }
            return table[0].name;
        }

        const EnumName<ShadingModel> kShadingModels[] =
        {
            {ShadingModel::Unlit, "Unlit"},
            {ShadingModel::DefaultLit, "Default Lit"},
            {ShadingModel::Preintegrated_Skin, "Preintegrated Skin"},
            {ShadingModel::Subsurface_Profile, "Subsurface Profile"},
            {ShadingModel::Hair, "Hair"},
            {ShadingModel::Eye, "Eye"},
            {ShadingModel::Cloth, "Cloth"},
            {ShadingModel::Clear_Coat, "Clear Coat"},
            {ShadingModel::Two_Sided_Foliage, "Two Sided Foliage"},
        };

        const EnumName<ShadowMethod> kShadowMethods[] =
        {
            {ShadowMethod::ClassicShadowMap, "ClassicShadowMap"},
            {ShadowMethod::VirtualShadowMap, "VirtualShadowMap"},
        };

        const EnumName<VSMVirtualPageDim> kVSMVirtualPageDims[] =
        {
            {VSMVirtualPageDim::Pages32_4K, "Pages32_4K"},
            {VSMVirtualPageDim::Pages64_8K, "Pages64_8K"},
            {VSMVirtualPageDim::Pages128_16K, "Pages128_16K"},
        };

        const EnumName<VSMPhysicalPoolPreset> kVSMPhysicalPoolPresets[] =
        {
            {VSMPhysicalPoolPreset::Pool256_2K, "Pool256_2K"},
            {VSMPhysicalPoolPreset::Pool1024_4K, "Pool1024_4K"},
            {VSMPhysicalPoolPreset::Pool4096_8K, "Pool4096_8K"},
        };

        const EnumName<ShadowType> kShadowTypes[] =
        {
            {ShadowType::Hard, "Hard"},
            {ShadowType::Soft, "Soft"},
        };

        const EnumName<ShadowQuality> kShadowQualities[] =
        {
            {ShadowQuality::Low, "Low"},
            {ShadowQuality::Middle, "Medium"},
            {ShadowQuality::High, "High"},
            {ShadowQuality::VeryHigh, "VeryHigh"},
        };

        const EnumName<BasicShapeType> kBasicShapeTypes[] =
        {
            {BasicShapeType::Cube, "Cube"},
            {BasicShapeType::Sphere, "Sphere"},
            {BasicShapeType::Plane, "Plane"},
        };

        const EnumName<HDRQuality> kHdrQualities[] =
        {
            {HDRQuality::Low, "Low"},
            {HDRQuality::High, "High"},
        };

        const EnumName<TonemapMode> kTonemapModes[] =
        {
            {TonemapMode::Neutral, "Neutral"},
            {TonemapMode::LMP, "LMP"},
            {TonemapMode::AMD, "AMD"},
            {TonemapMode::ACESFilm, "ACESFilm"},
            {TonemapMode::Uncharted2, "Uncharted2"},
            {TonemapMode::DX11DSK, "DX11DSK"},
            {TonemapMode::Filmic, "Filmic"},
        };

        const EnumName<ColorSpace> kColorSpaces[] =
        {
            {ColorSpace::ColorSpace_REC709, "ColorSpace_REC709"},
            {ColorSpace::ColorSpace_P3, "ColorSpace_P3"},
            {ColorSpace::ColorSpace_REC2020, "ColorSpace_REC2020"},
            {ColorSpace::ColorSpace_Display, "ColorSpace_Display"},
        };

        const EnumName<CAULDRON_DX12::DisplayMode> kDisplayModes[] =
        {
            {CAULDRON_DX12::DisplayMode::DISPLAYMODE_SDR, "DISPLAYMODE_SDR"},
            {CAULDRON_DX12::DisplayMode::DISPLAYMODE_FSHDR_Gamma22, "DISPLAYMODE_FSHDR_Gamma22"},
            {CAULDRON_DX12::DisplayMode::DISPLAYMODE_FSHDR_SCRGB, "DISPLAYMODE_FSHDR_SCRGB"},
            {CAULDRON_DX12::DisplayMode::DISPLAYMODE_HDR10_2084, "DISPLAYMODE_HDR10_2084"},
            {CAULDRON_DX12::DisplayMode::DISPLAYMODE_HDR10_SCRGB, "DISPLAYMODE_HDR10_SCRGB"},
        };

        const EnumName<AOBlurQuality> kAoBlurQualities[] =
        {
            {AOBlurQuality::Low, "Low"},
            {AOBlurQuality::Middle, "Middle"},
            {AOBlurQuality::High, "High"},
        };

        const EnumName<AODebugTarget> kAoDebugTargets[] =
        {
            {AODebugTarget::Importance, "Importance"},
            {AODebugTarget::HIZMipmap, "HIZMipmap"},
            {AODebugTarget::AO, "AO"},
        };

        const EnumName<DebugMode> kDebugModes[] =
        {
            {DebugMode::None, "None"},
            {DebugMode::AO, "AO"},
            {DebugMode::GIProbe, "GIProbe"},
            {DebugMode::Normal, "Normal"},
            {DebugMode::AABB, "AABB"},
            {DebugMode::Bloom, "Bloom"},
            {DebugMode::Velocity, "Velocity"},
            {DebugMode::GI, "GI"},
            {DebugMode::ShadowMask, "ShadowMask"},
            {DebugMode::Albedo, "Albedo"},
            {DebugMode::Emission, "Emission"},
            {DebugMode::Metallic, "Metallic"},
            {DebugMode::Roughness, "Roughness"},
            {DebugMode::ShadowMap, "ShadowMap"},
            {DebugMode::Specular, "Specular"},
            {DebugMode::WorldTangent, "WorldTangent"},
            {DebugMode::SceneDepth, "SceneDepth"},
            {DebugMode::Opacity, "Opacity"},
            {DebugMode::PreTonemapHDR, "PreTonemapHDR"},
            {DebugMode::PostTonemapHDR, "PostTonemapHDR"},
            {DebugMode::LightingOnly, "LightingOnly"},
            {DebugMode::ShadingModel, "ShadingModel"},
            {DebugMode::Wireframe, "Wireframe"},
            {DebugMode::SSSRHIZ, "SSSRHIZ"},
            {DebugMode::SSSRTileClassify, "SSSRTileClassify"},
            {DebugMode::SSSR, "SSSR"},
            {DebugMode::VSMClipmapLevel, "VSMClipmapLevel"},
            {DebugMode::VSMVirtualPage, "VSMVirtualPage"},
            {DebugMode::VSMPageRequest, "VSMPageRequest"},
            {DebugMode::VSMPageAllocation, "VSMPageAllocation"},
            {DebugMode::VSMPhysicalPool, "VSMPhysicalPool"},
        };

        const EnumName<DebugDownOrUp> kBloomDirections[] =
        {
            {DebugDownOrUp::Down, "Down"},
            {DebugDownOrUp::Up, "Up"},
        };

        const EnumName<SSSRTileClassifyDebugView> kSSSRTileClassifyDebugViews[] =
        {
            {SSSRTileClassifyDebugView::Classification, "Classification"},
            {SSSRTileClassifyDebugView::CopyFlags, "CopyFlags"},
        };

        const EnumName<SSSRDebugTarget> kSSSRDebugTargets[] =
        {
            {SSSRDebugTarget::None, "None"},
            {SSSRDebugTarget::HIZ, "HIZ"},
            {SSSRDebugTarget::TileClassify, "TileClassify"},
            {SSSRDebugTarget::Intersection, "Intersection"},
        };

        const EnumName<AutoExposureVisualizeDebugType> kAutoExposureVisualizeTypes[] =
        {
            {AutoExposureVisualizeDebugType::SceneColor, "SceneColor"},
            {AutoExposureVisualizeDebugType::HistogramDebug, "HistogramDebug"},
            {AutoExposureVisualizeDebugType::Luminance, "Luminance"},
        };

        const EnumName<LocalExposureVisualizationMode> kLocalExposureVisualizationModeNames[] =
        {
            {LocalExposureVisualizationMode::Overview, "Overview"},
            {LocalExposureVisualizationMode::LocalExposure, "LocalExposure"},
            {LocalExposureVisualizationMode::Thresholds, "Thresholds"},
            {LocalExposureVisualizationMode::FusionBase, "FusionBase"},
            {LocalExposureVisualizationMode::FusionShadows, "FusionShadows"},
            {LocalExposureVisualizationMode::FusionHighlights, "FusionHighlights"},
            {LocalExposureVisualizationMode::FusionWeights, "FusionWeights"},
        };

        const EnumName<Jitter::Type> kJitterTypes[] =
        {
            {Jitter::Type::Default, "Default"},
            {Jitter::Type::Uniform2, "Uniform2"},
            {Jitter::Type::Uniform4, "Uniform4"},
            {Jitter::Type::Uniform4Helix, "Uniform4Helix"},
            {Jitter::Type::Rotated4, "Rotated4"},
            {Jitter::Type::Rotated4Helix, "Rotated4Helix"},
            {Jitter::Type::Halton23X8, "Halton23X8"},
            {Jitter::Type::Halton23X16, "Halton23X16"},
            {Jitter::Type::Halton23X32, "Halton23X32"},
            {Jitter::Type::Halton23X64, "Halton23X64"},
        };

        constexpr const char* kFallbackModel = "glTF\\Sponza\\Sponza.gltf";
    }

    ConfigCache& ConfigCache::Get()
    {
        static ConfigCache cache;
        return cache;
    }

    bool ConfigCache::TryGetBool(const char* section, const char* key, bool& out) const
    {
        std::string text;
        if (!TryGet(section, key, text))
            return false;
        return ParseBool(text, out);
    }

    bool ConfigCache::TryGetInt(const char* section, const char* key, int& out) const
    {
        std::string text;
        if (!TryGet(section, key, text))
            return false;
        return ParseInt(text, out);
    }

    bool ConfigCache::TryGet(const char* section, const char* key, std::string& out) const
    {
        const auto it = m_scalars.find(MakeKey(section, key));
        if (it == m_scalars.end())
            return false;
        out = it->second;
        return true;
    }

    bool ConfigCache::TryGetBaseline(const char* section, const char* key, std::string& out) const
    {
        const auto it = m_baselineScalars.find(MakeKey(section, key));
        if (it == m_baselineScalars.end())
            return false;
        out = it->second;
        return true;
    }

    const std::vector<std::string>* ConfigCache::TryGetArray(const char* section, const char* key) const
    {
        const auto it = m_arrays.find(MakeKey(section, key));
        if (it == m_arrays.end())
            return nullptr;
        return &it->second;
    }

    const std::vector<std::string>* ConfigCache::TryGetBaselineArray(const char* section, const char* key) const
    {
        const auto it = m_baselineArrays.find(MakeKey(section, key));
        if (it == m_baselineArrays.end())
            return nullptr;
        return &it->second;
    }

    void ConfigCache::Ingest(const std::string& raw,
                             std::string& section,
                             std::unordered_set<std::string>& dotted)
    {
        const std::string line = Trim(raw);
        if (line.empty() || line.front() == ';' || line.front() == '#')
            return;

        if (line.front() == '[' && line.back() == ']')
        {
            section = Trim(line.substr(1, line.size() - 2));
            return;
        }

        const size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            ElysiaHelper::Log::Warn("Config: ignored line '%s'", line.c_str());
            return;
        }

        std::string name = Trim(line.substr(0, eq));
        const std::string value = Trim(line.substr(eq + 1));
        if (section.empty() || name.empty())
            return;

        char op = 0;
        if (name.front() == '+' || name.front() == '-' || name.front() == '.')
        {
            op = name.front();
            name = Trim(name.substr(1));
        }

        const std::string id = MakeKey(section, name);
        if (op == 0)
        {
            m_scalars[id] = value;
            return;
        }

        auto& list = m_arrays[id];
        if (op == '.')
        {
            if (dotted.insert(id).second)
                list.clear();
            if (!value.empty())
                list.push_back(value);
        }
        else if (op == '+')
        {
            if (!value.empty())
                list.push_back(value);
        }
        else
        {
            list.erase(std::remove(list.begin(), list.end(), value), list.end());
        }
    }

    void ConfigCache::LoadFile(const std::filesystem::path& path, bool required)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            if (required)
                ElysiaHelper::Log::Error("Config: missing %s", path.string().c_str());
            return;
        }

        std::stringstream buffer;
        buffer << file.rdbuf();
        std::string text = buffer.str();
        if (text.size() >= 3 &&
            static_cast<unsigned char>(text[0]) == 0xEF &&
            static_cast<unsigned char>(text[1]) == 0xBB &&
            static_cast<unsigned char>(text[2]) == 0xBF)
        {
            text.erase(0, 3);
        }

        std::string section;
        std::unordered_set<std::string> dotted;
        std::string line;
        std::istringstream lines(text);
        while (std::getline(lines, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            Ingest(line, section, dotted);
        }

        ElysiaHelper::Log::Info("Config: loaded %s", path.string().c_str());
    }

    void ConfigCache::LoadCommandLine()
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv == nullptr)
            return;

        const std::wstring prefix = L"-ini:Engine:";
        std::unordered_set<std::string> dotted;
        for (int i = 0; i < argc; ++i)
        {
            const std::wstring arg = argv[i];
            if (arg.rfind(prefix, 0) != 0)
                continue;

            const std::string spec = WideToUtf8(arg.substr(prefix.size()));
            if (spec.size() < 4 || spec.front() != '[')
                continue;
            const size_t close = spec.find(']');
            const size_t colon = close == std::string::npos ? std::string::npos : spec.find(':', close);
            if (close == std::string::npos || colon == std::string::npos)
                continue;

            std::string section = spec.substr(1, close - 1);
            Ingest(spec.substr(colon + 1), section, dotted);
            ElysiaHelper::Log::Info("Config: command line %s", spec.c_str());
        }
        LocalFree(argv);
    }

    void ConfigCache::LoadHierarchy()
    {
        m_scalars.clear();
        m_arrays.clear();
        m_baselineScalars.clear();
        m_baselineArrays.clear();

        const std::filesystem::path exe = ExeDirectory();
        LoadFile(exe / "Config" / "BaseEngine.ini", true);
        LoadFile(exe / "Config" / "DefaultEngine.ini", false);

        m_baselineScalars = m_scalars;
        m_baselineArrays = m_arrays;

        const std::filesystem::path savedPath = exe / "Saved" / "Config" / "Windows" / "Engine.ini";
        LoadFile(savedPath, false);

        // Seed content hash snapshot from existing Saved/Engine.ini so unchanged configs never rewrite disk.
        m_lastSavedContent.clear();
        m_lastSavedHash = 0;
        m_hasSavedSnapshot = false;
        m_hasLastSaveTime = false;
        {
            std::ifstream existing(savedPath, std::ios::binary);
            if (existing.is_open())
            {
                std::ostringstream ss;
                ss << existing.rdbuf();
                m_lastSavedContent = ss.str();
                m_lastSavedHash = static_cast<uint64_t>(xxh::GetHash(m_lastSavedContent));
                m_hasSavedSnapshot = true;
            }
        }
        LoadCommandLine();
    }

    void ConfigCache::Apply()
    {
        auto& data = UserData::GetInstance();

        data.hdrParameter.bShoulder = false;
        data.hdrParameter.SoftGap = 0.f;
        data.hdrParameter.HdrMax = 256.f;
        data.hdrParameter.LpmExposure = 8.f;
        data.hdrParameter.Contrast = 0.25f;
        data.hdrParameter.ShoulderContrast = 1.f;
        data.hdrParameter.Saturation = Vector3::Zero;
        data.hdrParameter.Crosstalk = Vector3(1.f, 0.5f, 1.f / 32.f);
        data.taaParameter.Enable = true;
        data.sharpenParameter.enable = false;
        data.sharpenParameter.sharpen = 0.f;
        data.GIParameter.enableLine = false;
        data.GIParameter.bHideInactiveProbe = false;
        data.GIParameter.bTextureVisualization = false;
        data.GIParameter.followCamera = true;
        data.GIParameter.lineWidth = 1.f;
        data.GIParameter.normalBias = 0.f;
        data.GIParameter.viewBias = 0.f;
        data.GIParameter.probeIrradianceThreshold = 0.f;
        data.GIParameter.probeBrightnessThreshold = 0.f;
        data.GIParameter.farCascadeScale = 3.f;
        data.GIParameter.probeSpacing = Vector3(2.f, 2.f, 2.f);
        data.bloomParameter.debugMode = DebugDownOrUp::Down;

        auto warn = [](const char* section, const char* key, const std::string& text)
        {
            ElysiaHelper::Log::Warn("Config: %s/%s has invalid value '%s'", section, key, text.c_str());
        };

        auto setBool = [&](const char* section, const char* key, bool& dst)
        {
            std::string text;
            if (!TryGet(section, key, text))
                return;
            bool value = false;
            if (!ParseBool(text, value))
            {
                warn(section, key, text);
                return;
            }
            dst = value;
        };
        auto setFloat = [&](const char* section, const char* key, float& dst)
        {
            std::string text;
            if (!TryGet(section, key, text))
                return;
            float value = 0.f;
            if (!ParseFloat(text, value))
            {
                warn(section, key, text);
                return;
            }
            dst = value;
        };
        auto setInt = [&](const char* section, const char* key, int& dst)
        {
            std::string text;
            if (!TryGet(section, key, text))
                return;
            int value = 0;
            if (!ParseInt(text, value))
            {
                warn(section, key, text);
                return;
            }
            dst = value;
        };
        auto setVector = [&](const char* section, const char* key, Vector3& dst)
        {
            std::string text;
            if (!TryGet(section, key, text))
                return;
            if (!ParseVector3(text, dst))
                warn(section, key, text);
        };
        auto setEnum = [&](const char* section, const char* key, auto& dst, const auto& table)
        {
            std::string text;
            if (!TryGet(section, key, text))
                return;
            if (!ParseEnum(text, table, dst))
                warn(section, key, text);
        };

        setVector("Light", "Color", data.lightColor);
        setVector("Light", "Direction", data.lightDir);
        setFloat("Light", "Intensity", data.lightIntensity);

        setEnum("Material", "ShadingModel", data.shadingModelID, kShadingModels);
        setVector("Material", "BaseColorTint", data.BaseColorTint);
        setFloat("Material", "Opacity", data.Opacity);
        setFloat("Material", "Cutoff", data.Cutoff);
        setFloat("Material", "NormalIntensity", data.NormalIntensity);
        setFloat("Material", "MetallicIntensity", data.MetallicIntensity);
        setFloat("Material", "RoughnessIntensity", data.RoughnessIntensity);
        setFloat("Material", "AmbientCubemapIntensity", data.AmbientCubemapIntensity);
        setFloat("Material", "Specular", data.Specular);
        setVector("Material", "AmbientCubemapTint", data.AmbientCubemapTint);
        setVector("Material", "EmissionTint", data.EmissionTint);

        setFloat("Subsurface", "CurveScale", data.subsurfaceScatterParameter.CurveScale);
        setFloat("Subsurface", "MinCurve", data.subsurfaceScatterParameter.MinCurve);
        setVector("Subsurface", "SubsurfaceColor", data.subsurfaceScatterParameter.SubsurfaceColor);
        setFloat("Subsurface", "ScatterRadius", data.subsurfaceScatterParameter.ScatterRadius);
        setFloat("Subsurface", "TransmissionScale", data.subsurfaceScatterParameter.TransmissionScale);
        setFloat("Subsurface", "TransmissionRange", data.subsurfaceScatterParameter.TransmissionRange);
        setFloat("Subsurface", "TransmissionEdgeGlow", data.subsurfaceScatterParameter.TransmissionEdgeGlow);

        setBool("Hair", "EnableMultiScatter", data.hairParameter.bEnableMultiScatter);
        setBool("Hair", "EnableR", data.hairParameter.bEnableR);
        setBool("Hair", "EnableTT", data.hairParameter.bEnableTT);
        setBool("Hair", "EnableTRT", data.hairParameter.bEnableTRT);
        setFloat("Hair", "BackLit", data.hairParameter.backLit);

        setEnum("Shadow", "Method", data.shadowParameter.shadowMethod, kShadowMethods);
        setEnum("Shadow", "Type", data.shadowParameter.shadowType, kShadowTypes);
        setEnum("Shadow", "Quality", data.shadowParameter.shadowQuality, kShadowQualities);
        setFloat("Shadow", "DepthBias", data.shadowParameter.shadowDepthBias);
        setFloat("Shadow", "SlopeDepthBias", data.shadowParameter.shadowSlopeDepthBias);
        setFloat("Shadow", "MaxSlopeDepthBias", data.shadowParameter.shadowMaxSlopeDepthBias);
        setFloat("Shadow", "Radius", data.shadowParameter.shadowRadius);
        setFloat("Shadow", "Distance", data.shadowParameter.shadowDistance);
        setBool("Shadow", "Enable", data.shadowParameter.EnableShadow);
        setBool("Shadow", "EnableTAA", data.shadowParameter.EnableTAA);

        setInt("VSM", "ClipmapCount", data.vsmParameter.clipmapCount);
        data.vsmParameter.clipmapCount = static_cast<int>(ClampVSMClipmapCount(data.vsmParameter.clipmapCount));
        setEnum("VSM", "VirtualPageDim", data.vsmParameter.virtualPageDim, kVSMVirtualPageDims);
        setEnum("VSM", "PhysicalPool", data.vsmParameter.physicalPool, kVSMPhysicalPoolPresets);
        setInt("VSM", "FirstLevel", data.vsmParameter.firstLevel);
        data.vsmParameter.firstLevel = ClampVSMFirstLevel(data.vsmParameter.firstLevel);
        setFloat("VSM", "ResolutionLodBias", data.vsmParameter.resolutionLodBias);
        setFloat("VSM", "NormalBiasTexels", data.vsmParameter.normalBiasTexels);
        setFloat("VSM", "MinZHalfRange", data.vsmParameter.minZHalfRange);

        setBool("HDR", "Enable", data.hdrParameter.IsUseHDR);
        setEnum("HDR", "Quality", data.hdrParameter.HDRLevel, kHdrQualities);
        setEnum("HDR", "Tonemap", data.hdrParameter.tonemapMode, kTonemapModes);
        setEnum("HDR", "ColorSpace", data.hdrParameter.colorSpace, kColorSpaces);
        setEnum("HDR", "DisplayMode", data.hdrParameter.displayMode, kDisplayModes);
        setFloat("HDR", "LocalExposure", data.hdrParameter.localExposure);
        setBool("HDR", "Shoulder", data.hdrParameter.bShoulder);
        setFloat("HDR", "SoftGap", data.hdrParameter.SoftGap);
        setFloat("HDR", "HdrMax", data.hdrParameter.HdrMax);
        setFloat("HDR", "Exposure", data.hdrParameter.LpmExposure);
        setFloat("HDR", "Contrast", data.hdrParameter.Contrast);
        setFloat("HDR", "ShoulderContrast", data.hdrParameter.ShoulderContrast);
        setFloat("HDR", "FilmSlope", data.hdrParameter.filmSlope);
        setFloat("HDR", "FilmToe", data.hdrParameter.filmToe);
        setFloat("HDR", "FilmShoulder", data.hdrParameter.filmShoulder);
        setFloat("HDR", "FilmBlackClip", data.hdrParameter.filmBlackClip);
        setFloat("HDR", "FilmWhiteClip", data.hdrParameter.filmWhiteClip);
        setVector("HDR", "Saturation", data.hdrParameter.Saturation);
        setVector("HDR", "Crosstalk", data.hdrParameter.Crosstalk);

        setBool("AO", "Enable", data.aoParameter.IsEnableAO);
        setFloat("AO", "Radius", data.aoParameter.Radius);
        setFloat("AO", "FadeRadius", data.aoParameter.FadeRadius);
        setFloat("AO", "FadeDistance", data.aoParameter.FadeDistance);
        setFloat("AO", "Bias", data.aoParameter.Bias);
        setFloat("AO", "IntensityMul", data.aoParameter.IntensityMul);
        setFloat("AO", "IntensityPow", data.aoParameter.IntensityPow);
        setBool("AO", "Lerp", data.aoParameter.IsLerpAO);
        setFloat("AO", "TAALerpFactor", data.aoParameter.TAALerpFactor);
        setBool("AO", "Blur", data.aoParameter.IsBlur);
        setInt("AO", "BlurCount", data.aoParameter.BlurCount);
        setEnum("AO", "BlurQuality", data.aoParameter.BlurQuality, kAoBlurQualities);
        setInt("AO", "BlurIntensity", data.aoParameter.BlurIntensity);
        setFloat("AO", "Sharpness", data.aoParameter.Sharpness);
        setEnum("AO", "DebugTarget", data.aoParameter.debugTarget, kAoDebugTargets);
        setFloat("AO", "HIZMipFactor", data.aoParameter.HIZMipFactor);
        setInt("AO", "HIZMipmap", data.aoParameter.HIZMipmap);
        setBool("AO", "TAA", data.aoParameter.IsTAA);
        setFloat("AO", "ImportanceIntensity", data.aoParameter.importanceIntensity);
        setFloat("AO", "HIZRadius", data.aoParameter.HIZRadius);

        setBool("GI", "EnableLine", data.GIParameter.enableLine);
        setBool("GI", "HideInactiveProbe", data.GIParameter.bHideInactiveProbe);
        setBool("GI", "TextureVisualization", data.GIParameter.bTextureVisualization);
        setBool("GI", "FollowCamera", data.GIParameter.followCamera);
        setFloat("GI", "LineWidth", data.GIParameter.lineWidth);
        setFloat("GI", "NormalBias", data.GIParameter.normalBias);
        setFloat("GI", "ViewBias", data.GIParameter.viewBias);
        setFloat("GI", "BlendWeight", data.GIParameter.blendWeight);
        setFloat("GI", "Gamma", data.GIParameter.gamma);
        setFloat("GI", "ProbeIrradianceThreshold", data.GIParameter.probeIrradianceThreshold);
        setFloat("GI", "ProbeBrightnessThreshold", data.GIParameter.probeBrightnessThreshold);
        setFloat("GI", "FarCascadeScale", data.GIParameter.farCascadeScale);
        setVector("GI", "ProbeSpacing", data.GIParameter.probeSpacing);
        setVector("GI", "ProbeGroupOrigin", data.GIParameter.probeGroupOrigin);

        setEnum("Debug", "Mode", data.debugMode, kDebugModes);
        NormalizeSSSRDebugMode(data.debugMode, data.sssrParameter);
        setInt("Debug", "MipmapLevel", data.mipmapLevel);
        setInt("Debug", "InstanceID", data.instanceID);
        setBool("Debug", "EnableHIZ", data.EnableHIZ);

        setBool("AutoExposure", "Enable", data.autoExposureParameter.enable);
        setBool("AutoExposure", "EnablePreExposure", data.autoExposureParameter.enablePreExposure);
        setBool("AutoExposure", "FusionEnable", data.autoExposureParameter.fusionEnable);
        setFloat("AutoExposure", "FusionHighlightContrast", data.autoExposureParameter.fusionHighlightContrast);
        setFloat("AutoExposure", "FusionShadowContrast", data.autoExposureParameter.fusionShadowContrast);
        setFloat("AutoExposure", "LowPercent", data.autoExposureParameter.lowPercent);
        setFloat("AutoExposure", "HighPercent", data.autoExposureParameter.highPercent);
        setFloat("AutoExposure", "HistogramLogMin", data.autoExposureParameter.minLogLuminance);
        setFloat("AutoExposure", "HistogramLogMax", data.autoExposureParameter.maxLogLuminance);
        setFloat("AutoExposure", "MinAverageLuminance", data.autoExposureParameter.minAverageLuminance);
        setFloat("AutoExposure", "MaxAverageLuminance", data.autoExposureParameter.maxAverageLuminance);
        setFloat("AutoExposure", "ExposureCompensation", data.autoExposureParameter.exposureCompensation);
        setBool("AutoExposure", "ExposureCompensationCurve",
                data.autoExposureParameter.exposureCompensationCurveEnable);
        {
            std::string curveText;
            if (TryGet("AutoExposure", "ExposureCompensationCurveKeys", curveText))
            {
                std::vector<AutoExposureCompensationCurveKey> keys;
                if (ParseCurveKeys(curveText, keys))
                    data.autoExposureParameter.exposureCompensationCurveKeys = std::move(keys);
                else
                    warn("AutoExposure", "ExposureCompensationCurveKeys", curveText);
            }
        }
        setFloat("AutoExposure", "MiddleGrey", data.autoExposureParameter.middleGrey);
        setFloat("AutoExposure", "SpeedUp", data.autoExposureParameter.speedUp);
        setFloat("AutoExposure", "SpeedDown", data.autoExposureParameter.speedDown);
        setFloat("AutoExposure", "ExponentialTransitionDistance", data.autoExposureParameter.exponentialTransitionDistance);
        setBool("AutoExposure", "VisualizeHDR", data.autoExposureParameter.visualizeHDR);
        setEnum("AutoExposure", "VisualizeDebugType", data.autoExposureParameter.visualizeDebugType,
                kAutoExposureVisualizeTypes);
        setFloat("AutoExposure", "VisualizeLuminanceScale", data.autoExposureParameter.visualizeLuminanceScale);
        setBool("AutoExposure", "VisualizeLocalExposure", data.autoExposureParameter.visualizeLocalExposure);
        setEnum("AutoExposure", "LocalExposureVisualizationMode",
                data.autoExposureParameter.localExposureVisualizationMode,
                kLocalExposureVisualizationModeNames);
        setFloat("AutoExposure", "LocalExposureHighlightThreshold",
                 data.autoExposureParameter.localExposureHighlightThreshold);
        setFloat("AutoExposure", "LocalExposureShadowThreshold",
                 data.autoExposureParameter.localExposureShadowThreshold);

        setBool("Bloom", "Enable", data.bloomParameter.enable);
        setFloat("Bloom", "Radius", data.bloomParameter.radius);
        setFloat("Bloom", "Intensity", data.bloomParameter.intensity);
        setInt("Bloom", "Mipmap", data.bloomParameter.mipmap);
        setEnum("Bloom", "DebugDirection", data.bloomParameter.debugMode, kBloomDirections);

        setBool("TAA", "Enable", data.taaParameter.Enable);
        setEnum("TAA", "Jitter", data.taaParameter.jitterType, kJitterTypes);
        setFloat("TAA", "JitterIntensity", data.taaParameter.jitterIntensity);
        setFloat("TAA", "StaticWeight", data.taaParameter.staticWeight);
        setFloat("TAA", "DynamicWeight", data.taaParameter.dynamicWeight);
        setFloat("TAA", "MaxWeight", data.taaParameter.maxWeight);
        setFloat("TAA", "SampleRate", data.taaParameter.sampleRate);

        setBool("Sharpen", "Enable", data.sharpenParameter.enable);
        setFloat("Sharpen", "Amount", data.sharpenParameter.sharpen);

        setBool("SSGI", "Enable", data.ssgiParameter.enable);
        setFloat("SSGI", "Intensity", data.ssgiParameter.intensity);
        setFloat("SSGI", "MaxDistance", data.ssgiParameter.maxDistance);
        setFloat("SSGI", "Thickness", data.ssgiParameter.thickness);
        setFloat("SSGI", "SelfBias", data.ssgiParameter.selfBias);
        setFloat("SSGI", "HistoryWeight", data.ssgiParameter.historyWeight);

        setBool("SSSR", "Enable", data.sssrParameter.enable);
        setFloat("SSSR", "RoughnessThreshold", data.sssrParameter.roughnessThreshold);
        int samplesPerQuad = static_cast<int>(data.sssrParameter.samplesPerQuad);
        setInt("SSSR", "SamplesPerQuad", samplesPerQuad);
        data.sssrParameter.samplesPerQuad = ClampSSSRSamplesPerQuad(samplesPerQuad);
        int mostDetailedMip = static_cast<int>(data.sssrParameter.mostDetailedMip);
        setInt("SSSR", "MostDetailedMip", mostDetailedMip);
        data.sssrParameter.mostDetailedMip = ClampSSSRMostDetailedMip(mostDetailedMip);
        int minTraversalOccupancy = static_cast<int>(data.sssrParameter.minTraversalOccupancy);
        setInt("SSSR", "MinTraversalOccupancy", minTraversalOccupancy);
        data.sssrParameter.minTraversalOccupancy = ClampSSSRMinTraversalOccupancy(minTraversalOccupancy);
        int maxRaySteps = static_cast<int>(data.sssrParameter.maxRaySteps);
        setInt("SSSR", "MaxRaySteps", maxRaySteps);
        data.sssrParameter.maxRaySteps = ClampSSSRMaxRaySteps(maxRaySteps);
        setFloat("SSSR", "Thickness", data.sssrParameter.thickness);
        setFloat("SSSR", "Intensity", data.sssrParameter.intensity);
        setBool("SSSR", "EnableDenoise", data.sssrParameter.enableDenoise);
        setBool("SSSR", "EnableVarianceGuidedTracing", data.sssrParameter.enableVarianceGuidedTracing);
        setFloat("SSSR", "TemporalStabilityFactor", data.sssrParameter.temporalStabilityFactor);
        data.sssrParameter.temporalStabilityFactor =
            ClampSSSRTemporalStability(data.sssrParameter.temporalStabilityFactor);
        setFloat("SSSR", "TemporalVarianceThreshold", data.sssrParameter.temporalVarianceThreshold);
        data.sssrParameter.temporalVarianceThreshold =
            ClampSSSRVarianceThreshold(data.sssrParameter.temporalVarianceThreshold);
        int maxAccumulatedSamples = static_cast<int>(data.sssrParameter.maxAccumulatedSamples);
        setInt("SSSR", "MaxAccumulatedSamples", maxAccumulatedSamples);
        data.sssrParameter.maxAccumulatedSamples = ClampSSSRMaxAccumulatedSamples(maxAccumulatedSamples);
        setEnum("SSSR", "DebugTarget", data.sssrParameter.debugTarget, kSSSRDebugTargets);
        setEnum("SSSR", "TileClassifyDebugView", data.sssrParameter.tileClassifyDebugView, kSSSRTileClassifyDebugViews);
        NormalizeSSSRDebugMode(data.debugMode, data.sssrParameter);

        if (const auto* paths = TryGetArray("Startup", "ModelPath"))
        {
            g_ModelPaths.clear();
            for (const std::string& path : *paths)
                g_ModelPaths.push_back(Utf8ToWide(path));
        }
        else if (g_ModelPaths.empty())
        {
            g_ModelPaths.emplace_back(Utf8ToWide(kFallbackModel));
        }

        g_ModelTransforms.assign(g_ModelPaths.size(), SavedModelTransform{});
        auto loadTransformArray = [&](const char* key, Vector3 SavedModelTransform::* member)
        {
            const auto* values = TryGetArray("Startup", key);
            if (!values)
                return;
            const size_t count = (std::min)(values->size(), g_ModelTransforms.size());
            for (size_t i = 0; i < count; ++i)
            {
                Vector3 parsed = g_ModelTransforms[i].*member;
                if (!ParseVector3((*values)[i], parsed))
                {
                    warn("Startup", key, (*values)[i]);
                    continue;
                }
                g_ModelTransforms[i].*member = parsed;
                g_ModelTransforms[i].valid = true;
            }
        };
        loadTransformArray("ModelLocation", &SavedModelTransform::location);
        loadTransformArray("ModelRotation", &SavedModelTransform::rotationEuler);
        loadTransformArray("ModelScale", &SavedModelTransform::scale);

        const auto* lightLocations = TryGetArray("Startup", "DirectionalLightLocation");
        g_HasExplicitDirectionalLights = lightLocations != nullptr;
        g_DirectionalLights.clear();
        if (lightLocations)
        {
            g_DirectionalLights.resize(lightLocations->size());
            for (size_t i = 0; i < lightLocations->size(); ++i)
            {
                g_DirectionalLights[i].shadow = data.shadowParameter;
                if (!ParseVector3((*lightLocations)[i], g_DirectionalLights[i].location))
                    warn("Startup", "DirectionalLightLocation", (*lightLocations)[i]);
            }

            auto loadLightVec = [&](const char* key, Vector3 SavedDirectionalLight::* member)
            {
                const auto* values = TryGetArray("Startup", key);
                if (!values)
                    return;
                const size_t count = (std::min)(values->size(), g_DirectionalLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    Vector3 parsed = g_DirectionalLights[i].*member;
                    if (!ParseVector3((*values)[i], parsed))
                    {
                        warn("Startup", key, (*values)[i]);
                        continue;
                    }
                    g_DirectionalLights[i].*member = parsed;
                }
            };
            auto loadLightFloat = [&](const char* key, float SavedDirectionalLight::* member)
            {
                const auto* values = TryGetArray("Startup", key);
                if (!values)
                    return;
                const size_t count = (std::min)(values->size(), g_DirectionalLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    float parsed = g_DirectionalLights[i].*member;
                    if (!ParseFloat((*values)[i], parsed))
                    {
                        warn("Startup", key, (*values)[i]);
                        continue;
                    }
                    g_DirectionalLights[i].*member = parsed;
                }
            };
            auto loadLightShadowFloat = [&](const char* key, float ShadowParameter::* member)
            {
                const auto* values = TryGetArray("Startup", key);
                if (!values)
                    return;
                const size_t count = (std::min)(values->size(), g_DirectionalLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    float parsed = g_DirectionalLights[i].shadow.*member;
                    if (!ParseFloat((*values)[i], parsed))
                    {
                        warn("Startup", key, (*values)[i]);
                        continue;
                    }
                    g_DirectionalLights[i].shadow.*member = parsed;
                }
            };
            auto loadLightShadowBool = [&](const char* key, bool ShadowParameter::* member)
            {
                const auto* values = TryGetArray("Startup", key);
                if (!values)
                    return;
                const size_t count = (std::min)(values->size(), g_DirectionalLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    bool parsed = g_DirectionalLights[i].shadow.*member;
                    if (!ParseBool((*values)[i], parsed))
                    {
                        warn("Startup", key, (*values)[i]);
                        continue;
                    }
                    g_DirectionalLights[i].shadow.*member = parsed;
                }
            };
            auto loadLightShadowEnum = [&](const char* key, auto member, const auto& table)
            {
                const auto* values = TryGetArray("Startup", key);
                if (!values)
                    return;
                const size_t count = (std::min)(values->size(), g_DirectionalLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    auto parsed = g_DirectionalLights[i].shadow.*member;
                    if (!ParseEnum((*values)[i], table, parsed))
                    {
                        warn("Startup", key, (*values)[i]);
                        continue;
                    }
                    g_DirectionalLights[i].shadow.*member = parsed;
                }
            };

            loadLightVec("DirectionalLightRotation", &SavedDirectionalLight::rotationEuler);
            loadLightVec("DirectionalLightColor", &SavedDirectionalLight::color);
            loadLightFloat("DirectionalLightIntensity", &SavedDirectionalLight::intensity);
            loadLightFloat("DirectionalLightSourceAngle", &SavedDirectionalLight::sourceAngleDegrees);
            loadLightShadowBool("DirectionalLightCastShadows", &ShadowParameter::EnableShadow);
            loadLightShadowEnum("DirectionalLightShadowType", &ShadowParameter::shadowType, kShadowTypes);
            loadLightShadowEnum("DirectionalLightShadowQuality", &ShadowParameter::shadowQuality, kShadowQualities);
            loadLightShadowFloat("DirectionalLightShadowBias", &ShadowParameter::shadowDepthBias);
            loadLightShadowFloat("DirectionalLightShadowSlopeBias", &ShadowParameter::shadowSlopeDepthBias);
            loadLightShadowFloat("DirectionalLightShadowMaxSlopeBias", &ShadowParameter::shadowMaxSlopeDepthBias);
            loadLightShadowFloat("DirectionalLightShadowRadius", &ShadowParameter::shadowRadius);
            loadLightShadowFloat("DirectionalLightShadowDistance", &ShadowParameter::shadowDistance);
            loadLightShadowBool("DirectionalLightShadowTAA", &ShadowParameter::EnableTAA);

            if (const auto* names = TryGetArray("Startup", "DirectionalLightName"))
            {
                const size_t count = (std::min)(names->size(), g_DirectionalLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    if (!(*names)[i].empty())
                        g_DirectionalLights[i].name = (*names)[i];
                }
            }
            if (const auto* flags = TryGetArray("Startup", "DirectionalLightAtmosphereSun"))
            {
                const size_t count = (std::min)(flags->size(), g_DirectionalLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    bool parsed = g_DirectionalLights[i].atmosphereSun;
                    if (!ParseBool((*flags)[i], parsed))
                    {
                        warn("Startup", "DirectionalLightAtmosphereSun", (*flags)[i]);
                        continue;
                    }
                    g_DirectionalLights[i].atmosphereSun = parsed;
                }
            }
            else if (!g_DirectionalLights.empty())
            {
                g_DirectionalLights[0].atmosphereSun = true;
            }
        }

        const auto* skyLocations = TryGetArray("Startup", "SkyLightLocation");
        g_HasExplicitSkyLights = skyLocations != nullptr;
        g_SkyLights.clear();
        if (skyLocations)
        {
            g_SkyLights.resize(skyLocations->size());
            for (size_t i = 0; i < skyLocations->size(); ++i)
            {
                if (!ParseVector3((*skyLocations)[i], g_SkyLights[i].location))
                    warn("Startup", "SkyLightLocation", (*skyLocations)[i]);
            }

            auto loadSkyVec = [&](const char* key, Vector3 SavedSkyLight::* member)
            {
                const auto* values = TryGetArray("Startup", key);
                if (!values)
                    return;
                const size_t count = (std::min)(values->size(), g_SkyLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    Vector3 parsed = g_SkyLights[i].*member;
                    if (!ParseVector3((*values)[i], parsed))
                        warn("Startup", key, (*values)[i]);
                    g_SkyLights[i].*member = parsed;
                }
            };
            auto loadSkyFloat = [&](const char* key, float SavedSkyLight::* member)
            {
                const auto* values = TryGetArray("Startup", key);
                if (!values)
                    return;
                const size_t count = (std::min)(values->size(), g_SkyLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    float parsed = g_SkyLights[i].*member;
                    if (!ParseFloat((*values)[i], parsed))
                        warn("Startup", key, (*values)[i]);
                    g_SkyLights[i].*member = parsed;
                }
            };
            loadSkyVec("SkyLightRotation", &SavedSkyLight::rotationEuler);
            loadSkyVec("SkyLightColor", &SavedSkyLight::color);
            loadSkyVec("SkyLightLowerHemisphereColor", &SavedSkyLight::lowerHemisphereColor);
            loadSkyFloat("SkyLightIntensity", &SavedSkyLight::intensity);
            loadSkyFloat("SkyLightIndirectLightingIntensity", &SavedSkyLight::indirectLightingIntensity);
            if (const auto* names = TryGetArray("Startup", "SkyLightName"))
            {
                const size_t count = (std::min)(names->size(), g_SkyLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    if (!(*names)[i].empty())
                        g_SkyLights[i].name = (*names)[i];
                }
            }
            if (const auto* flags = TryGetArray("Startup", "SkyLightLowerHemisphereIsBlack"))
            {
                const size_t count = (std::min)(flags->size(), g_SkyLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    bool parsed = g_SkyLights[i].lowerHemisphereIsBlack;
                    if (!ParseBool((*flags)[i], parsed))
                        warn("Startup", "SkyLightLowerHemisphereIsBlack", (*flags)[i]);
                    g_SkyLights[i].lowerHemisphereIsBlack = parsed;
                }
            }
            if (const auto* flags = TryGetArray("Startup", "SkyLightAffectsWorld"))
            {
                const size_t count = (std::min)(flags->size(), g_SkyLights.size());
                for (size_t i = 0; i < count; ++i)
                {
                    bool parsed = g_SkyLights[i].affectsWorld;
                    if (!ParseBool((*flags)[i], parsed))
                        warn("Startup", "SkyLightAffectsWorld", (*flags)[i]);
                    g_SkyLights[i].affectsWorld = parsed;
                }
            }
        }

        const auto* shapeTypes = TryGetArray("Startup", "BasicShapeType");
        g_HasExplicitBasicShapes = shapeTypes != nullptr;
        g_BasicShapes.clear();
        if (shapeTypes)
        {
            g_BasicShapes.resize(shapeTypes->size());
            for (size_t i = 0; i < shapeTypes->size(); ++i)
            {
                BasicShapeType parsed = BasicShapeType::Cube;
                if (!ParseEnum((*shapeTypes)[i], kBasicShapeTypes, parsed))
                    warn("Startup", "BasicShapeType", (*shapeTypes)[i]);
                g_BasicShapes[i].type = parsed;
                g_BasicShapes[i].name = GetBasicShapeTypeName(parsed);
            }

            auto loadShapeVec = [&](const char* key, Vector3 SavedBasicShape::* member)
            {
                const auto* values = TryGetArray("Startup", key);
                if (!values)
                    return;
                const size_t count = (std::min)(values->size(), g_BasicShapes.size());
                for (size_t i = 0; i < count; ++i)
                {
                    Vector3 parsed = g_BasicShapes[i].*member;
                    if (!ParseVector3((*values)[i], parsed))
                    {
                        warn("Startup", key, (*values)[i]);
                        continue;
                    }
                    g_BasicShapes[i].*member = parsed;
                }
            };
            loadShapeVec("BasicShapeLocation", &SavedBasicShape::location);
            loadShapeVec("BasicShapeRotation", &SavedBasicShape::rotationEuler);
            loadShapeVec("BasicShapeScale", &SavedBasicShape::scale);

            if (const auto* names = TryGetArray("Startup", "BasicShapeName"))
            {
                const size_t count = (std::min)(names->size(), g_BasicShapes.size());
                for (size_t i = 0; i < count; ++i)
                {
                    if (!(*names)[i].empty())
                        g_BasicShapes[i].name = (*names)[i];
                }
            }
        }

        std::string cameraLocation;
        if (TryGet("Camera", "Location", cameraLocation) &&
            ParseVector3(cameraLocation, g_CameraPose.location))
        {
            setFloat("Camera", "Pitch", g_CameraPose.pitch);
            setFloat("Camera", "Yaw", g_CameraPose.yaw);
            g_CameraPose.valid = true;
        }
    }

    bool ConfigCache::SaveDiff(bool forceWrite) const
    {
        const auto now = std::chrono::steady_clock::now();
        if (!forceWrite && m_hasLastSaveTime)
        {
            const double elapsedSec = std::chrono::duration<double>(now - m_lastSaveTime).count();
            if (elapsedSec < kMinSaveIntervalSeconds)
                return false;
        }

        std::ostringstream out;
        out << "; User overrides. Only keys that differ from BaseEngine.ini + DefaultEngine.ini.\n";
        std::string currentSection;

        auto begin = [&](const char* section)
        {
            if (currentSection == section)
                return;
            if (!currentSection.empty())
                out << "\n";
            currentSection = section;
            out << "[" << section << "]\n";
        };

        auto emitString = [&](const char* section, const char* key, const std::string& live)
        {
            std::string baseline;
            if (!TryGetBaseline(section, key, baseline))
            {
                begin(section);
                out << key << "=" << live << "\n";
                return;
            }
            if (baseline == live)
                return;
            begin(section);
            out << key << "=" << live << "\n";
        };
        auto emitBool = [&](const char* section, const char* key, bool live)
        {
            std::string baseline;
            if (!TryGetBaseline(section, key, baseline))
            {
                begin(section);
                out << key << "=" << (live ? "true" : "false") << "\n";
                return;
            }
            bool parsed = false;
            if (ParseBool(baseline, parsed) && parsed == live)
                return;
            begin(section);
            out << key << "=" << (live ? "true" : "false") << "\n";
        };
        auto emitFloat = [&](const char* section, const char* key, float live)
        {
            std::string baseline;
            if (!TryGetBaseline(section, key, baseline))
            {
                begin(section);
                out << key << "=" << FormatFloat(live) << "\n";
                return;
            }
            float parsed = 0.f;
            if (ParseFloat(baseline, parsed) && parsed == live)
                return;
            begin(section);
            out << key << "=" << FormatFloat(live) << "\n";
        };
        auto emitInt = [&](const char* section, const char* key, int live)
        {
            std::string baseline;
            if (!TryGetBaseline(section, key, baseline))
            {
                begin(section);
                out << key << "=" << live << "\n";
                return;
            }
            int parsed = 0;
            if (ParseInt(baseline, parsed) && parsed == live)
                return;
            begin(section);
            out << key << "=" << live << "\n";
        };
        auto emitVector = [&](const char* section, const char* key, const Vector3& live)
        {
            std::string baseline;
            if (!TryGetBaseline(section, key, baseline))
            {
                begin(section);
                out << key << "=" << FormatVector3(live) << "\n";
                return;
            }
            Vector3 parsed = live;
            if (ParseVector3(baseline, parsed) && parsed.x == live.x && parsed.y == live.y && parsed.z == live.z)
                return;
            begin(section);
            out << key << "=" << FormatVector3(live) << "\n";
        };
        auto emitEnum = [&](const char* section, const char* key, auto live, const auto& table)
        {
            std::string baseline;
            if (!TryGetBaseline(section, key, baseline))
            {
                begin(section);
                out << key << "=" << NameOf(live, table) << "\n";
                return;
            }
            decltype(live) parsed = live;
            if (ParseEnum(baseline, table, parsed) && parsed == live)
                return;
            begin(section);
            out << key << "=" << NameOf(live, table) << "\n";
        };

        const auto& data = UserData::GetInstance();

        std::vector<std::string> livePaths;
        livePaths.reserve(g_ModelPaths.size());
        for (const std::wstring& path : g_ModelPaths)
            livePaths.push_back(WideToUtf8(path));
        const std::vector<std::string>* baselinePaths = TryGetBaselineArray("Startup", "ModelPath");
        const bool pathsMatch = baselinePaths != nullptr && *baselinePaths == livePaths;
        const bool fallbackOnly = baselinePaths == nullptr && livePaths.size() == 1 && livePaths[0] == kFallbackModel;
        if (!pathsMatch && !fallbackOnly)
        {
            begin("Startup");
            if (livePaths.empty())
            {
                out << ".ModelPath=\n";
            }
            else
            {
                for (size_t i = 0; i < livePaths.size(); ++i)
                    out << (i == 0 ? "." : "+") << "ModelPath=" << livePaths[i] << "\n";
            }
        }

        bool anySavedTransform = false;
        for (const auto& saved : g_ModelTransforms)
        {
            if (saved.valid)
            {
                anySavedTransform = true;
                break;
            }
        }

        auto emitVecArray = [&](const char* key, Vector3 SavedModelTransform::* member, const Vector3& fallback)
        {
            if (g_ModelPaths.empty() || !anySavedTransform)
                return;

            std::vector<std::string> live;
            live.reserve(g_ModelPaths.size());
            for (size_t i = 0; i < g_ModelPaths.size(); ++i)
            {
                Vector3 value = fallback;
                if (i < g_ModelTransforms.size() && g_ModelTransforms[i].valid)
                    value = g_ModelTransforms[i].*member;
                live.push_back(FormatVector3(value));
            }

            const std::vector<std::string>* baseline = TryGetBaselineArray("Startup", key);
            if (baseline != nullptr && *baseline == live)
                return;

            begin("Startup");
            for (size_t i = 0; i < live.size(); ++i)
                out << (i == 0 ? "." : "+") << key << "=" << live[i] << "\n";
        };
        emitVecArray("ModelLocation", &SavedModelTransform::location, Vector3::Zero);
        emitVecArray("ModelRotation", &SavedModelTransform::rotationEuler, Vector3::Zero);
        emitVecArray("ModelScale", &SavedModelTransform::scale, Vector3::One);

        if (g_HasExplicitDirectionalLights || !g_DirectionalLights.empty())
        {
            auto emitLightArray = [&](const char* key, const std::vector<std::string>& live)
            {
                const std::vector<std::string>* baseline = TryGetBaselineArray("Startup", key);
                if (baseline != nullptr && *baseline == live)
                    return;

                begin("Startup");
                if (live.empty())
                {
                    out << "." << key << "=\n";
                    return;
                }
                for (size_t i = 0; i < live.size(); ++i)
                    out << (i == 0 ? "." : "+") << key << "=" << live[i] << "\n";
            };

            std::vector<std::string> names;
            std::vector<std::string> locations;
            std::vector<std::string> rotations;
            std::vector<std::string> colors;
            std::vector<std::string> intensities;
            std::vector<std::string> sourceAngles;
            std::vector<std::string> atmosphereSuns;
            std::vector<std::string> castShadows;
            std::vector<std::string> shadowTypes;
            std::vector<std::string> shadowQualities;
            std::vector<std::string> shadowBiases;
            std::vector<std::string> shadowSlopeBiases;
            std::vector<std::string> shadowMaxSlopeBiases;
            std::vector<std::string> shadowRadii;
            std::vector<std::string> shadowDistances;
            std::vector<std::string> shadowTaas;
            names.reserve(g_DirectionalLights.size());
            locations.reserve(g_DirectionalLights.size());
            rotations.reserve(g_DirectionalLights.size());
            colors.reserve(g_DirectionalLights.size());
            intensities.reserve(g_DirectionalLights.size());
            sourceAngles.reserve(g_DirectionalLights.size());
            atmosphereSuns.reserve(g_DirectionalLights.size());
            castShadows.reserve(g_DirectionalLights.size());
            shadowTypes.reserve(g_DirectionalLights.size());
            shadowQualities.reserve(g_DirectionalLights.size());
            shadowBiases.reserve(g_DirectionalLights.size());
            shadowSlopeBiases.reserve(g_DirectionalLights.size());
            shadowMaxSlopeBiases.reserve(g_DirectionalLights.size());
            shadowRadii.reserve(g_DirectionalLights.size());
            shadowDistances.reserve(g_DirectionalLights.size());
            shadowTaas.reserve(g_DirectionalLights.size());
            for (const auto& light : g_DirectionalLights)
            {
                names.push_back(light.name);
                locations.push_back(FormatVector3(light.location));
                rotations.push_back(FormatVector3(light.rotationEuler));
                colors.push_back(FormatVector3(light.color));
                intensities.push_back(FormatFloat(light.intensity));
                sourceAngles.push_back(FormatFloat(light.sourceAngleDegrees));
                atmosphereSuns.push_back(light.atmosphereSun ? "true" : "false");
                castShadows.push_back(light.shadow.EnableShadow ? "true" : "false");
                shadowTypes.push_back(NameOf(light.shadow.shadowType, kShadowTypes));
                shadowQualities.push_back(NameOf(light.shadow.shadowQuality, kShadowQualities));
                shadowBiases.push_back(FormatFloat(light.shadow.shadowDepthBias));
                shadowSlopeBiases.push_back(FormatFloat(light.shadow.shadowSlopeDepthBias));
                shadowMaxSlopeBiases.push_back(FormatFloat(light.shadow.shadowMaxSlopeDepthBias));
                shadowRadii.push_back(FormatFloat(light.shadow.shadowRadius));
                shadowDistances.push_back(FormatFloat(light.shadow.shadowDistance));
                shadowTaas.push_back(light.shadow.EnableTAA ? "true" : "false");
            }

            emitLightArray("DirectionalLightName", names);
            emitLightArray("DirectionalLightLocation", locations);
            emitLightArray("DirectionalLightRotation", rotations);
            emitLightArray("DirectionalLightColor", colors);
            emitLightArray("DirectionalLightIntensity", intensities);
            emitLightArray("DirectionalLightSourceAngle", sourceAngles);
            emitLightArray("DirectionalLightAtmosphereSun", atmosphereSuns);
            emitLightArray("DirectionalLightCastShadows", castShadows);
            emitLightArray("DirectionalLightShadowType", shadowTypes);
            emitLightArray("DirectionalLightShadowQuality", shadowQualities);
            emitLightArray("DirectionalLightShadowBias", shadowBiases);
            emitLightArray("DirectionalLightShadowSlopeBias", shadowSlopeBiases);
            emitLightArray("DirectionalLightShadowMaxSlopeBias", shadowMaxSlopeBiases);
            emitLightArray("DirectionalLightShadowRadius", shadowRadii);
            emitLightArray("DirectionalLightShadowDistance", shadowDistances);
            emitLightArray("DirectionalLightShadowTAA", shadowTaas);
        }

        if (g_HasExplicitSkyLights || !g_SkyLights.empty())
        {
            auto emitSkyArray = [&](const char* key, const std::vector<std::string>& live)
            {
                const std::vector<std::string>* baseline = TryGetBaselineArray("Startup", key);
                if (baseline != nullptr && *baseline == live)
                    return;

                begin("Startup");
                if (live.empty())
                {
                    out << "." << key << "=\n";
                    return;
                }
                for (size_t i = 0; i < live.size(); ++i)
                    out << (i == 0 ? "." : "+") << key << "=" << live[i] << "\n";
            };

            std::vector<std::string> names;
            std::vector<std::string> locations;
            std::vector<std::string> rotations;
            std::vector<std::string> colors;
            std::vector<std::string> intensities;
            std::vector<std::string> indirects;
            std::vector<std::string> lowerFlags;
            std::vector<std::string> lowerColors;
            std::vector<std::string> affects;
            names.reserve(g_SkyLights.size());
            for (const auto& light : g_SkyLights)
            {
                names.push_back(light.name);
                locations.push_back(FormatVector3(light.location));
                rotations.push_back(FormatVector3(light.rotationEuler));
                colors.push_back(FormatVector3(light.color));
                intensities.push_back(FormatFloat(light.intensity));
                indirects.push_back(FormatFloat(light.indirectLightingIntensity));
                lowerFlags.push_back(light.lowerHemisphereIsBlack ? "true" : "false");
                lowerColors.push_back(FormatVector3(light.lowerHemisphereColor));
                affects.push_back(light.affectsWorld ? "true" : "false");
            }
            emitSkyArray("SkyLightName", names);
            emitSkyArray("SkyLightLocation", locations);
            emitSkyArray("SkyLightRotation", rotations);
            emitSkyArray("SkyLightColor", colors);
            emitSkyArray("SkyLightIntensity", intensities);
            emitSkyArray("SkyLightIndirectLightingIntensity", indirects);
            emitSkyArray("SkyLightLowerHemisphereIsBlack", lowerFlags);
            emitSkyArray("SkyLightLowerHemisphereColor", lowerColors);
            emitSkyArray("SkyLightAffectsWorld", affects);
        }

        if (g_HasExplicitBasicShapes || !g_BasicShapes.empty())
        {
            auto emitShapeArray = [&](const char* key, const std::vector<std::string>& live)
            {
                const std::vector<std::string>* baseline = TryGetBaselineArray("Startup", key);
                if (baseline != nullptr && *baseline == live)
                    return;

                begin("Startup");
                if (live.empty())
                {
                    out << "." << key << "=\n";
                    return;
                }
                for (size_t i = 0; i < live.size(); ++i)
                    out << (i == 0 ? "." : "+") << key << "=" << live[i] << "\n";
            };

            std::vector<std::string> types;
            std::vector<std::string> names;
            std::vector<std::string> locations;
            std::vector<std::string> rotations;
            std::vector<std::string> scales;
            types.reserve(g_BasicShapes.size());
            names.reserve(g_BasicShapes.size());
            locations.reserve(g_BasicShapes.size());
            rotations.reserve(g_BasicShapes.size());
            scales.reserve(g_BasicShapes.size());
            for (const auto& shape : g_BasicShapes)
            {
                types.push_back(NameOf(shape.type, kBasicShapeTypes));
                names.push_back(shape.name);
                locations.push_back(FormatVector3(shape.location));
                rotations.push_back(FormatVector3(shape.rotationEuler));
                scales.push_back(FormatVector3(shape.scale));
            }

            emitShapeArray("BasicShapeType", types);
            emitShapeArray("BasicShapeName", names);
            emitShapeArray("BasicShapeLocation", locations);
            emitShapeArray("BasicShapeRotation", rotations);
            emitShapeArray("BasicShapeScale", scales);
        }

        emitVector("Light", "Color", data.lightColor);
        emitVector("Light", "Direction", data.lightDir);
        emitFloat("Light", "Intensity", data.lightIntensity);

        emitEnum("Material", "ShadingModel", data.shadingModelID, kShadingModels);
        emitVector("Material", "BaseColorTint", data.BaseColorTint);
        emitFloat("Material", "Opacity", data.Opacity);
        emitFloat("Material", "Cutoff", data.Cutoff);
        emitFloat("Material", "NormalIntensity", data.NormalIntensity);
        emitFloat("Material", "MetallicIntensity", data.MetallicIntensity);
        emitFloat("Material", "RoughnessIntensity", data.RoughnessIntensity);
        emitFloat("Material", "AmbientCubemapIntensity", data.AmbientCubemapIntensity);
        emitFloat("Material", "Specular", data.Specular);
        emitVector("Material", "AmbientCubemapTint", data.AmbientCubemapTint);
        emitVector("Material", "EmissionTint", data.EmissionTint);

        emitFloat("Subsurface", "CurveScale", data.subsurfaceScatterParameter.CurveScale);
        emitFloat("Subsurface", "MinCurve", data.subsurfaceScatterParameter.MinCurve);
        emitVector("Subsurface", "SubsurfaceColor", data.subsurfaceScatterParameter.SubsurfaceColor);
        emitFloat("Subsurface", "ScatterRadius", data.subsurfaceScatterParameter.ScatterRadius);
        emitFloat("Subsurface", "TransmissionScale", data.subsurfaceScatterParameter.TransmissionScale);
        emitFloat("Subsurface", "TransmissionRange", data.subsurfaceScatterParameter.TransmissionRange);
        emitFloat("Subsurface", "TransmissionEdgeGlow", data.subsurfaceScatterParameter.TransmissionEdgeGlow);

        emitBool("Hair", "EnableMultiScatter", data.hairParameter.bEnableMultiScatter);
        emitBool("Hair", "EnableR", data.hairParameter.bEnableR);
        emitBool("Hair", "EnableTT", data.hairParameter.bEnableTT);
        emitBool("Hair", "EnableTRT", data.hairParameter.bEnableTRT);
        emitFloat("Hair", "BackLit", data.hairParameter.backLit);

        emitEnum("Shadow", "Method", data.shadowParameter.shadowMethod, kShadowMethods);
        emitEnum("Shadow", "Type", data.shadowParameter.shadowType, kShadowTypes);
        emitEnum("Shadow", "Quality", data.shadowParameter.shadowQuality, kShadowQualities);
        emitFloat("Shadow", "DepthBias", data.shadowParameter.shadowDepthBias);
        emitFloat("Shadow", "SlopeDepthBias", data.shadowParameter.shadowSlopeDepthBias);
        emitFloat("Shadow", "MaxSlopeDepthBias", data.shadowParameter.shadowMaxSlopeDepthBias);
        emitFloat("Shadow", "Radius", data.shadowParameter.shadowRadius);
        emitFloat("Shadow", "Distance", data.shadowParameter.shadowDistance);
        emitBool("Shadow", "Enable", data.shadowParameter.EnableShadow);
        emitBool("Shadow", "EnableTAA", data.shadowParameter.EnableTAA);

        emitInt("VSM", "ClipmapCount", data.vsmParameter.clipmapCount);
        emitEnum("VSM", "VirtualPageDim", data.vsmParameter.virtualPageDim, kVSMVirtualPageDims);
        emitEnum("VSM", "PhysicalPool", data.vsmParameter.physicalPool, kVSMPhysicalPoolPresets);
        emitInt("VSM", "FirstLevel", data.vsmParameter.firstLevel);
        emitFloat("VSM", "ResolutionLodBias", data.vsmParameter.resolutionLodBias);
        emitFloat("VSM", "NormalBiasTexels", data.vsmParameter.normalBiasTexels);
        emitFloat("VSM", "MinZHalfRange", data.vsmParameter.minZHalfRange);

        emitBool("HDR", "Enable", data.hdrParameter.IsUseHDR);
        emitEnum("HDR", "Quality", data.hdrParameter.HDRLevel, kHdrQualities);
        emitEnum("HDR", "Tonemap", data.hdrParameter.tonemapMode, kTonemapModes);
        emitEnum("HDR", "ColorSpace", data.hdrParameter.colorSpace, kColorSpaces);
        emitEnum("HDR", "DisplayMode", data.hdrParameter.displayMode, kDisplayModes);
        emitFloat("HDR", "LocalExposure", data.hdrParameter.localExposure);
        emitBool("HDR", "Shoulder", data.hdrParameter.bShoulder);
        emitFloat("HDR", "SoftGap", data.hdrParameter.SoftGap);
        emitFloat("HDR", "HdrMax", data.hdrParameter.HdrMax);
        emitFloat("HDR", "Exposure", data.hdrParameter.LpmExposure);
        emitFloat("HDR", "Contrast", data.hdrParameter.Contrast);
        emitFloat("HDR", "ShoulderContrast", data.hdrParameter.ShoulderContrast);
        emitFloat("HDR", "FilmSlope", data.hdrParameter.filmSlope);
        emitFloat("HDR", "FilmToe", data.hdrParameter.filmToe);
        emitFloat("HDR", "FilmShoulder", data.hdrParameter.filmShoulder);
        emitFloat("HDR", "FilmBlackClip", data.hdrParameter.filmBlackClip);
        emitFloat("HDR", "FilmWhiteClip", data.hdrParameter.filmWhiteClip);
        emitVector("HDR", "Saturation", data.hdrParameter.Saturation);
        emitVector("HDR", "Crosstalk", data.hdrParameter.Crosstalk);

        emitBool("AO", "Enable", data.aoParameter.IsEnableAO);
        emitFloat("AO", "Radius", data.aoParameter.Radius);
        emitFloat("AO", "FadeRadius", data.aoParameter.FadeRadius);
        emitFloat("AO", "FadeDistance", data.aoParameter.FadeDistance);
        emitFloat("AO", "Bias", data.aoParameter.Bias);
        emitFloat("AO", "IntensityMul", data.aoParameter.IntensityMul);
        emitFloat("AO", "IntensityPow", data.aoParameter.IntensityPow);
        emitBool("AO", "Lerp", data.aoParameter.IsLerpAO);
        emitFloat("AO", "TAALerpFactor", data.aoParameter.TAALerpFactor);
        emitBool("AO", "Blur", data.aoParameter.IsBlur);
        emitInt("AO", "BlurCount", data.aoParameter.BlurCount);
        emitEnum("AO", "BlurQuality", data.aoParameter.BlurQuality, kAoBlurQualities);
        emitInt("AO", "BlurIntensity", data.aoParameter.BlurIntensity);
        emitFloat("AO", "Sharpness", data.aoParameter.Sharpness);
        emitEnum("AO", "DebugTarget", data.aoParameter.debugTarget, kAoDebugTargets);
        emitFloat("AO", "HIZMipFactor", data.aoParameter.HIZMipFactor);
        emitInt("AO", "HIZMipmap", data.aoParameter.HIZMipmap);
        emitBool("AO", "TAA", data.aoParameter.IsTAA);
        emitFloat("AO", "ImportanceIntensity", data.aoParameter.importanceIntensity);
        emitFloat("AO", "HIZRadius", data.aoParameter.HIZRadius);

        emitBool("GI", "EnableLine", data.GIParameter.enableLine);
        emitBool("GI", "HideInactiveProbe", data.GIParameter.bHideInactiveProbe);
        emitBool("GI", "TextureVisualization", data.GIParameter.bTextureVisualization);
        emitBool("GI", "FollowCamera", data.GIParameter.followCamera);
        emitFloat("GI", "LineWidth", data.GIParameter.lineWidth);
        emitFloat("GI", "NormalBias", data.GIParameter.normalBias);
        emitFloat("GI", "ViewBias", data.GIParameter.viewBias);
        emitFloat("GI", "BlendWeight", data.GIParameter.blendWeight);
        emitFloat("GI", "Gamma", data.GIParameter.gamma);
        emitFloat("GI", "ProbeIrradianceThreshold", data.GIParameter.probeIrradianceThreshold);
        emitFloat("GI", "ProbeBrightnessThreshold", data.GIParameter.probeBrightnessThreshold);
        emitFloat("GI", "FarCascadeScale", data.GIParameter.farCascadeScale);
        emitVector("GI", "ProbeSpacing", data.GIParameter.probeSpacing);
        emitVector("GI", "ProbeGroupOrigin", data.GIParameter.probeGroupOrigin);

        emitEnum("Debug", "Mode", data.debugMode, kDebugModes);
        emitInt("Debug", "MipmapLevel", data.mipmapLevel);
        emitInt("Debug", "InstanceID", data.instanceID);
        emitBool("Debug", "EnableHIZ", data.EnableHIZ);

        emitBool("AutoExposure", "Enable", data.autoExposureParameter.enable);
        emitBool("AutoExposure", "EnablePreExposure", data.autoExposureParameter.enablePreExposure);
        emitBool("AutoExposure", "FusionEnable", data.autoExposureParameter.fusionEnable);
        emitFloat("AutoExposure", "FusionHighlightContrast", data.autoExposureParameter.fusionHighlightContrast);
        emitFloat("AutoExposure", "FusionShadowContrast", data.autoExposureParameter.fusionShadowContrast);
        emitFloat("AutoExposure", "LowPercent", data.autoExposureParameter.lowPercent);
        emitFloat("AutoExposure", "HighPercent", data.autoExposureParameter.highPercent);
        emitFloat("AutoExposure", "HistogramLogMin", data.autoExposureParameter.minLogLuminance);
        emitFloat("AutoExposure", "HistogramLogMax", data.autoExposureParameter.maxLogLuminance);
        emitFloat("AutoExposure", "MinAverageLuminance", data.autoExposureParameter.minAverageLuminance);
        emitFloat("AutoExposure", "MaxAverageLuminance", data.autoExposureParameter.maxAverageLuminance);
        emitFloat("AutoExposure", "ExposureCompensation", data.autoExposureParameter.exposureCompensation);
        emitBool("AutoExposure", "ExposureCompensationCurve",
                 data.autoExposureParameter.exposureCompensationCurveEnable);
        emitString("AutoExposure", "ExposureCompensationCurveKeys",
                   FormatCurveKeys(data.autoExposureParameter.exposureCompensationCurveKeys));
        emitFloat("AutoExposure", "MiddleGrey", data.autoExposureParameter.middleGrey);
        emitFloat("AutoExposure", "SpeedUp", data.autoExposureParameter.speedUp);
        emitFloat("AutoExposure", "SpeedDown", data.autoExposureParameter.speedDown);
        emitFloat("AutoExposure", "ExponentialTransitionDistance", data.autoExposureParameter.exponentialTransitionDistance);
        emitBool("AutoExposure", "VisualizeHDR", data.autoExposureParameter.visualizeHDR);
        emitEnum("AutoExposure", "VisualizeDebugType", data.autoExposureParameter.visualizeDebugType,
                 kAutoExposureVisualizeTypes);
        emitFloat("AutoExposure", "VisualizeLuminanceScale", data.autoExposureParameter.visualizeLuminanceScale);
        emitBool("AutoExposure", "VisualizeLocalExposure", data.autoExposureParameter.visualizeLocalExposure);
        emitEnum("AutoExposure", "LocalExposureVisualizationMode",
                 data.autoExposureParameter.localExposureVisualizationMode,
                 kLocalExposureVisualizationModeNames);
        emitFloat("AutoExposure", "LocalExposureHighlightThreshold",
                  data.autoExposureParameter.localExposureHighlightThreshold);
        emitFloat("AutoExposure", "LocalExposureShadowThreshold",
                  data.autoExposureParameter.localExposureShadowThreshold);

        emitBool("Bloom", "Enable", data.bloomParameter.enable);
        emitFloat("Bloom", "Radius", data.bloomParameter.radius);
        emitFloat("Bloom", "Intensity", data.bloomParameter.intensity);
        emitInt("Bloom", "Mipmap", data.bloomParameter.mipmap);
        emitEnum("Bloom", "DebugDirection", data.bloomParameter.debugMode, kBloomDirections);

        emitBool("TAA", "Enable", data.taaParameter.Enable);
        emitEnum("TAA", "Jitter", data.taaParameter.jitterType, kJitterTypes);
        emitFloat("TAA", "JitterIntensity", data.taaParameter.jitterIntensity);
        emitFloat("TAA", "StaticWeight", data.taaParameter.staticWeight);
        emitFloat("TAA", "DynamicWeight", data.taaParameter.dynamicWeight);
        emitFloat("TAA", "MaxWeight", data.taaParameter.maxWeight);
        emitFloat("TAA", "SampleRate", data.taaParameter.sampleRate);

        emitBool("Sharpen", "Enable", data.sharpenParameter.enable);
        emitFloat("Sharpen", "Amount", data.sharpenParameter.sharpen);

        emitBool("SSGI", "Enable", data.ssgiParameter.enable);
        emitFloat("SSGI", "Intensity", data.ssgiParameter.intensity);
        emitFloat("SSGI", "MaxDistance", data.ssgiParameter.maxDistance);
        emitFloat("SSGI", "Thickness", data.ssgiParameter.thickness);
        emitFloat("SSGI", "SelfBias", data.ssgiParameter.selfBias);
        emitFloat("SSGI", "HistoryWeight", data.ssgiParameter.historyWeight);

        emitBool("SSSR", "Enable", data.sssrParameter.enable);
        emitFloat("SSSR", "RoughnessThreshold", data.sssrParameter.roughnessThreshold);
        emitInt("SSSR", "SamplesPerQuad", static_cast<int>(data.sssrParameter.samplesPerQuad));
        emitInt("SSSR", "MostDetailedMip", static_cast<int>(data.sssrParameter.mostDetailedMip));
        emitInt("SSSR", "MinTraversalOccupancy", static_cast<int>(data.sssrParameter.minTraversalOccupancy));
        emitInt("SSSR", "MaxRaySteps", static_cast<int>(data.sssrParameter.maxRaySteps));
        emitFloat("SSSR", "Thickness", data.sssrParameter.thickness);
        emitFloat("SSSR", "Intensity", data.sssrParameter.intensity);
        emitBool("SSSR", "EnableDenoise", data.sssrParameter.enableDenoise);
        emitBool("SSSR", "EnableVarianceGuidedTracing", data.sssrParameter.enableVarianceGuidedTracing);
        emitFloat("SSSR", "TemporalStabilityFactor", data.sssrParameter.temporalStabilityFactor);
        emitFloat("SSSR", "TemporalVarianceThreshold", data.sssrParameter.temporalVarianceThreshold);
        emitInt("SSSR", "MaxAccumulatedSamples", static_cast<int>(data.sssrParameter.maxAccumulatedSamples));
        emitEnum("SSSR", "DebugTarget", data.sssrParameter.debugTarget, kSSSRDebugTargets);
        emitEnum("SSSR", "TileClassifyDebugView", data.sssrParameter.tileClassifyDebugView, kSSSRTileClassifyDebugViews);

        if (g_CameraPose.valid)
        {
            emitVector("Camera", "Location", g_CameraPose.location);
            emitFloat("Camera", "Pitch", g_CameraPose.pitch);
            emitFloat("Camera", "Yaw", g_CameraPose.yaw);
        }

        const std::string content = out.str();
        const uint64_t contentHash = static_cast<uint64_t>(xxh::GetHash(content));
        if (m_hasSavedSnapshot && contentHash == m_lastSavedHash && content == m_lastSavedContent)
        {
            m_lastSaveTime = now;
            m_hasLastSaveTime = true;
            return false;
        }

        const std::filesystem::path saved = ExeDirectory() / "Saved" / "Config" / "Windows" / "Engine.ini";
        std::error_code ec;
        std::filesystem::create_directories(saved.parent_path(), ec);
        if (ec)
        {
            ElysiaHelper::Log::Error("Config: cannot create %s", saved.parent_path().string().c_str());
            return false;
        }

        const std::filesystem::path temp = saved.wstring() + L".tmp";
        {
            std::ofstream file(temp, std::ios::binary | std::ios::trunc);
            if (!file.is_open())
            {
                ElysiaHelper::Log::Error("Config: cannot write %s", temp.string().c_str());
                return false;
            }
            file.write(content.data(), static_cast<std::streamsize>(content.size()));
            if (!file.good())
            {
                ElysiaHelper::Log::Error("Config: failed writing %s", temp.string().c_str());
                return false;
            }
        }

        std::filesystem::rename(temp, saved, ec);
        if (ec)
        {
            std::error_code fallbackEc;
            std::filesystem::copy_file(temp, saved, std::filesystem::copy_options::overwrite_existing, fallbackEc);
            std::filesystem::remove(temp, fallbackEc);
            if (fallbackEc)
            {
                ElysiaHelper::Log::Error("Config: failed replacing %s", saved.string().c_str());
                return false;
            }
        }

        m_lastSavedContent = content;
        m_lastSavedHash = contentHash;
        m_hasSavedSnapshot = true;
        m_lastSaveTime = now;
        m_hasLastSaveTime = true;
        return true;
    }
}
