// Resource-pack asset catalog: manifest discovery, language tables and
// texture bookkeeping. Texture decoding itself (PNG) is provided by the
// pack compiler stage; this layer tracks what exists, its identity and its
// digest so the renderer atlas builder can stream pages on demand.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace obsidian::assets {

struct PackManifest {
    std::string uuid;
    std::string version;
    std::string name;
    int headerVersion = 0;
    std::vector<std::string> moduleTypes;
    [[nodiscard]] bool valid() const { return !uuid.empty() && headerVersion > 0; }
};

[[nodiscard]] std::optional<PackManifest> parsePackManifest(std::string_view jsonText);

struct PackInfo {
    std::filesystem::path directory;
    PackManifest manifest;
    size_t textureCount = 0;
    size_t languageCount = 0;
};

// Scans one directory level for pack folders containing manifest.json.
[[nodiscard]] std::vector<PackInfo> scanPacks(const std::filesystem::path& root);

// Loads a Bedrock .lang file ("key=value" lines, // comments, %% escapes).
class LangTable {
public:
    bool load(std::string_view text);
    [[nodiscard]] std::string translate(std::string_view key) const; // key itself when absent
    [[nodiscard]] size_t size() const { return entries_.size(); }

private:
    std::unordered_map<std::string, std::string> entries_;
};

// Simple file helpers (binary-safe).
[[nodiscard]] std::optional<std::vector<uint8_t>> readFileBytes(const std::filesystem::path& path);
[[nodiscard]] std::optional<std::string> readFileText(const std::filesystem::path& path);
bool writeFileBytes(const std::filesystem::path& path, std::span<const uint8_t> data);
bool writeFileText(const std::filesystem::path& path, std::string_view text);

} // namespace obsidian::assets
