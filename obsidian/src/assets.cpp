#include "obsidian/assets.hpp"

#include "obsidian/json.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace obsidian::assets {

std::optional<PackManifest> parsePackManifest(std::string_view jsonText) {
    auto root = json::parse(jsonText);
    if (!root || root->type != json::Value::Type::Object) return std::nullopt;
    PackManifest manifest;
    const json::Value* header = root->find("header");
    if (header != nullptr) {
        manifest.uuid = header->getString("uuid");
        manifest.version = header->getString("version");
        manifest.name = header->getString("name");
        manifest.headerVersion = header->getInt("min_engine_version", 0);
        if (manifest.headerVersion == 0) {
            // min_engine_version is an array in real manifests.
            const json::Value* mev = header->find("min_engine_version");
            if (mev != nullptr && mev->type == json::Value::Type::Array && !mev->array.empty())
                manifest.headerVersion = int(mev->array.front().number);
        }
    }
    const json::Value* modules = root->find("modules");
    if (modules != nullptr && modules->type == json::Value::Type::Array) {
        for (const auto& m : modules->array) manifest.moduleTypes.push_back(m.getString("type"));
    }
    return manifest;
}

std::vector<PackInfo> scanPacks(const std::filesystem::path& root) {
    std::vector<PackInfo> out;
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) return out;
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        if (ec) break;
        if (!entry.is_directory()) continue;
        auto manifestPath = entry.path() / "manifest.json";
        auto text = readFileText(manifestPath);
        if (!text) continue;
        auto manifest = parsePackManifest(*text);
        if (!manifest || !manifest->valid()) continue;
        PackInfo info;
        info.directory = entry.path();
        info.manifest = *manifest;
        auto texturesDir = entry.path() / "textures";
        if (std::filesystem::is_directory(texturesDir)) {
            for (const auto& tex : std::filesystem::recursive_directory_iterator(texturesDir, ec)) {
                if (ec) break;
                if (tex.is_regular_file() && tex.path().extension() == ".png") ++info.textureCount;
            }
        }
        auto langDir = entry.path() / "texts";
        if (std::filesystem::is_directory(langDir)) {
            for (const auto& lang : std::filesystem::directory_iterator(langDir, ec)) {
                if (ec) break;
                if (lang.is_regular_file() && lang.path().extension() == ".lang") ++info.languageCount;
            }
        }
        out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const PackInfo& a, const PackInfo& b) {
        return a.manifest.uuid < b.manifest.uuid;
    });
    return out;
}

bool LangTable::load(std::string_view text) {
    std::istringstream lines{std::string(text)};
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.rfind("//", 0) == 0 || line.rfind("##", 0) == 0) continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string value = line.substr(eq + 1);
        // Collapse Bedrock's %% escape to a literal %.
        std::string cleaned;
        cleaned.reserve(value.size());
        for (size_t i = 0; i < value.size(); ++i) {
            if (value[i] == '%' && i + 1 < value.size() && value[i + 1] == '%') {
                cleaned += '%';
                ++i;
            } else {
                cleaned += value[i];
            }
        }
        entries_[std::move(key)] = std::move(cleaned);
    }
    return !entries_.empty();
}

std::string LangTable::translate(std::string_view key) const {
    auto it = entries_.find(std::string(key));
    return it == entries_.end() ? std::string(key) : it->second;
}

std::optional<std::vector<uint8_t>> readFileBytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    in.seekg(0, std::ios::end);
    std::streamoff size = in.tellg();
    if (size < 0) return std::nullopt;
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> data;
    data.resize(static_cast<size_t>(size));
    if (!data.empty() && !in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size())))
        return std::nullopt;
    return data;
}

std::optional<std::string> readFileText(const std::filesystem::path& path) {
    auto bytes = readFileBytes(path);
    if (!bytes) return std::nullopt;
    return std::string(bytes->begin(), bytes->end());
}

bool writeFileBytes(const std::filesystem::path& path, std::span<const uint8_t> data) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    if (!data.empty())
        out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    return bool(out);
}

bool writeFileText(const std::filesystem::path& path, std::string_view text) {
    return writeFileBytes(path, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

} // namespace obsidian::assets
