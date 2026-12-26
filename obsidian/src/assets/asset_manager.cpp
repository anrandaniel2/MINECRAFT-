#include "obsidian/assets/asset_manager.hpp"

#include <algorithm>

#include "obsidian/base/log.hpp"
#include "obsidian/base/time.hpp"
#include "obsidian/platform/filesystem.hpp"
#include "obsidian/platform/platform.hpp"

namespace obsidian::assets {
namespace {

// Pack directories are searched in this order; the first one that contains `manifest.json` wins.
constexpr const char* kPackCandidates[] = {
    "resource_pack",
    "packs/resource_pack",
    "bedrock-samples/resource_pack",
    "../assets/resource_pack",
};

std::string strip_extension(std::string path) {
    const std::size_t dot = path.find_last_of('.');
    return dot == std::string::npos ? path : path.substr(0, dot);
}

}  // namespace

base::Status AssetManager::initialize(const platform::Paths& paths, const std::string& pack_root) {
    const double start = base::monotonic_seconds();
    font_ = BitmapFont::create_builtin();

    std::string root = pack_root;
    if (root.empty()) {
        for (const char* candidate : kPackCandidates) {
            const std::string full = platform::join_path(paths.asset_dir, candidate);
            if (platform::file_exists(platform::join_path(full, "manifest.json"))) {
                root = full;
                break;
            }
        }
    }

    if (!root.empty() && platform::directory_exists(root)) {
        read_manifest(root);
        load_pack_textures(root);
        load_ui_documents(root);
        pack_.root = root;
        pack_.loaded = true;
        OBS_INFO("assets", "pack '%s' loaded: %zu textures, %zu ui documents", pack_.name.c_str(),
                 statistics_.textures_loaded, statistics_.ui_documents);
    } else {
        OBS_INFO("assets", "no resource pack found under '%s'; using procedural atlas",
                 paths.asset_dir.c_str());
    }

    atlas_ = build_atlas(textures_, 16);
    statistics_.textures_fallback = atlas_.fallback_tiles;
    statistics_.atlas_bytes = atlas_.image.byte_size();
    statistics_.load_seconds = base::monotonic_seconds() - start;
    OBS_INFO("assets", "atlas %ux%u (%u tiles, %u fallback), font %ux%u, %.1f ms",
             atlas_.image.width, atlas_.image.height,
             static_cast<unsigned>(atlas_.tiles.size()), atlas_.fallback_tiles,
             font_.glyph_width(), font_.glyph_height(), statistics_.load_seconds * 1000.0);
    return base::Status{};
}

void AssetManager::read_manifest(const std::string& root) {
    auto text = platform::read_text_file(platform::join_path(root, "manifest.json"));
    if (!text) {
        return;
    }
    auto parsed = base::parse_json(text.value());
    if (!parsed) {
        OBS_WARN("assets", "manifest.json is not valid JSON: %s",
                 std::string(parsed.error().message()).c_str());
        return;
    }
    const base::JsonValue& manifest = parsed.value();
    const base::JsonValue* header = manifest.find("header");
    if (header == nullptr) {
        return;
    }
    pack_.name = header->string_or("name", "unnamed-pack");
    pack_.uuid = header->string_or("uuid", "");
    if (const base::JsonValue* version = header->find("version"); version != nullptr) {
        if (version->is_array() && version->size() >= 3) {
            pack_.version = std::to_string(version[0].as_int()) + "." +
                            std::to_string(version[1].as_int()) + "." +
                            std::to_string(version[2].as_int());
        } else {
            pack_.version = version->as_string_or("0.0.0");
        }
    }
}

void AssetManager::load_pack_textures(const std::string& root) {
    // `textures/terrain_texture.json` maps logical tile names to texture paths, which is how the
    // reference client resolves block faces; `textures/blocks/*.png` is the fallback convention.
    std::unordered_map<std::string, std::string> tile_paths;
    const std::string terrain_json = platform::join_path(root, "textures/terrain_texture.json");
    if (platform::file_exists(terrain_json)) {
        auto text = platform::read_text_file(terrain_json);
        if (text) {
            auto parsed = base::parse_json(text.value());
            if (parsed) {
                const base::JsonValue* data = parsed.value().find("texture_data");
                if (data != nullptr && data->is_object()) {
                    for (const std::string& name : data->keys()) {
                        const base::JsonValue& entry = data->at(name);
                        const base::JsonValue* textures = entry.find("textures");
                        if (textures == nullptr) {
                            continue;
                        }
                        const base::JsonValue& first = (*textures)[0];
                        const std::string path = first.is_object()
                                                     ? first.string_or("path", "")
                                                     : first.as_string_or("");
                        if (!path.empty()) {
                            tile_paths[name] = path;
                        }
                    }
                }
            }
        }
    }

    for (const auto& entry : tile_paths) {
        const std::string png = platform::join_path(root, entry.second + ".png");
        auto bytes = platform::read_binary_file(png);
        if (!bytes) {
            continue;
        }
        auto image = decode_png(bytes.value().data(), bytes.value().size());
        if (!image) {
            OBS_WARN("assets", "cannot decode %s: %s", png.c_str(),
                     std::string(image.error().message()).c_str());
            continue;
        }
        textures_[entry.first] = std::move(image.value());
        ++statistics_.textures_loaded;
    }

    // Whatever the terrain index did not name, take from the conventional blocks directory so
    // pack-only tiles (grass_top, log_side, ...) still resolve.
    auto files = platform::find_files(platform::join_path(root, "textures/blocks"), ".png");
    if (!files) {
        return;
    }
    for (const std::string& path : files.value()) {
        const std::string name = strip_extension(platform::file_name(path));
        if (textures_.count(name) != 0u) {
            continue;
        }
        auto bytes = platform::read_binary_file(path);
        if (!bytes) {
            continue;
        }
        auto image = decode_png(bytes.value().data(), bytes.value().size());
        if (!image) {
            continue;
        }
        textures_[name] = std::move(image.value());
        ++statistics_.textures_loaded;
    }
}

void AssetManager::load_ui_documents(const std::string& root) {
    auto files = platform::find_files(platform::join_path(root, "ui"), ".json");
    if (!files) {
        return;
    }
    for (const std::string& path : files.value()) {
        auto text = platform::read_text_file(path);
        if (!text) {
            continue;
        }
        auto parsed = base::parse_json(text.value());
        if (!parsed) {
            OBS_WARN("assets", "ui document %s is not valid JSON", path.c_str());
            continue;
        }
        std::string id = strip_extension(platform::file_name(path));
        ui_documents_.push_back(UiDocument{std::move(id), path, std::move(parsed.value())});
        ++statistics_.ui_documents;
    }
    std::sort(ui_documents_.begin(), ui_documents_.end(),
              [](const UiDocument& a, const UiDocument& b) { return a.id < b.id; });
}

const UiDocument* AssetManager::ui_document(std::string_view id) const {
    for (const UiDocument& document : ui_documents_) {
        if (document.id == id) {
            return &document;
        }
    }
    return nullptr;
}

const base::JsonValue* AssetManager::ui_json(std::string_view id) const {
    if (const UiDocument* exact = ui_document(id); exact != nullptr) {
        return &exact->root;
    }
    for (const UiDocument& document : ui_documents_) {
        if (document.id.size() >= id.size() &&
            document.id.compare(document.id.size() - id.size(), id.size(), id) == 0) {
            return &document.root;
        }
    }
    return nullptr;
}

const Image* AssetManager::texture(std::string_view name) const {
    const auto found = textures_.find(std::string{name});
    return found == textures_.end() ? nullptr : &found->second;
}

}  // namespace obsidian::assets
