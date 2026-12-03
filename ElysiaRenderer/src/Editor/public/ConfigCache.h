#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ElysiaRenderer
{
    // Layered ini cache. Base, then Default, then Saved, then the command line.
    // Saved stores only keys that differ from the first two layers.
    class ConfigCache
    {
    public:
        static ConfigCache& Get();

        void LoadHierarchy();
        void Apply();
        // Returns true if Saved/Config/Windows/Engine.ini was written to disk.
        // Skips disk I/O when throttled (unless forceWrite) or when serialized content hash is unchanged.
        bool SaveDiff(bool forceWrite = false) const;

        bool TryGetBool(const char* section, const char* key, bool& out) const;
        bool TryGetInt(const char* section, const char* key, int& out) const;

    private:
        ConfigCache() = default;

        static constexpr double kMinSaveIntervalSeconds = 1.0;

        std::unordered_map<std::string, std::string> m_scalars;
        std::unordered_map<std::string, std::vector<std::string>> m_arrays;
        std::unordered_map<std::string, std::string> m_baselineScalars;
        std::unordered_map<std::string, std::vector<std::string>> m_baselineArrays;

        mutable std::string m_lastSavedContent;
        mutable uint64_t m_lastSavedHash = 0;
        mutable bool m_hasSavedSnapshot = false;
        mutable bool m_hasLastSaveTime = false;
        mutable std::chrono::steady_clock::time_point m_lastSaveTime{};

        bool TryGet(const char* section, const char* key, std::string& out) const;
        bool TryGetBaseline(const char* section, const char* key, std::string& out) const;
        const std::vector<std::string>* TryGetArray(const char* section, const char* key) const;
        const std::vector<std::string>* TryGetBaselineArray(const char* section, const char* key) const;

        void LoadFile(const std::filesystem::path& path, bool required);
        void LoadCommandLine();
        void Ingest(const std::string& line,
                    std::string& section,
                    std::unordered_set<std::string>& dotted);
    };
}
