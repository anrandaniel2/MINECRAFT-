// Asset loading: resource pack discovery, texture atlas, fonts and JSON-UI documents.
//
// The reference client's pack layout is the model: a resource pack is a directory (or an unpacked
// archive) containing `textures/`, `ui/`, `font/` and a `manifest.json`. Obsidian reads the same
// layout, so a user's existing packs keep working, and falls back to procedural tiles plus the
// built-in bitmap font when no pack is installed.
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "obsidian/assets/font.hpp"
#include "obsidian/assets/image.hpp"
#include "obsidian/assets/texture_atlas.hpp"
#include "obsidian/base/json.hpp"
#include "obsidian/base/result.hpp"

namespace obsidian::platform {
struct Paths;
}

namespace obsidian::assets {

struct PackInfo {
    std::string name = "obsidian-builtin";
    std::string uuid;
    std::string version;
    std::string root;
    bool loaded = false;
    std::size_t texture_count = 0;
};

struct UiDocument {
    std::string id;      // pack-relative path without extension, e.g. "hud_screen"
    std::string source;  // full path
    base::JsonValue root;
};

struct AssetStatistics {
    std::size_t textures_loaded = 0;
    std::size_t textures_fallback = 0;
    std::size_t ui_documents = 0;
    std::size_t atlas_bytes = 0;
    double load_seconds = 0.0;
};

class AssetManager {
public:
    // Loads the atlas, font and UI documents. `pack_root` overrides pack discovery entirely (tests
    // and the benchmark harness point it at a fixture). Returns an error only for unusable input;
    // a missing pack is a normal, fully functional state.
    [[nodiscard]] base::Status initialize(const platform::Paths& paths,
                                          const std::string& pack_root = {});

    [[nodiscard]] const AtlasBuildResult& atlas() const noexcept { return atlas_; }
    [[nodiscard]] const BitmapFont& font() const noexcept { return font_; }
    [[nodiscard]] const PackInfo& pack() const noexcept { return pack_; }
    [[nodiscard]] bool using_pack() const noexcept { return pack_.loaded; }
    [[nodiscard]] const AssetStatistics& statistics() const noexcept { return statistics_; }

    [[nodiscard]] const std::vector<UiDocument>& ui_documents() const noexcept {
        return ui_documents_;
    }
    [[nodiscard]] const UiDocument* ui_document(std::string_view id) const;
    // Looks a document up by id, then by suffix so "hud_screen" finds
    // "resource_pack/ui/hud_screen.json".
    [[nodiscard]] const base::JsonValue* ui_json(std::string_view id) const;
    // Raw texture by tile name (pack image or procedural fallback).
    [[nodiscard]] const Image* texture(std::string_view name) const;
    // Combined atlas as an RGBA8 texture descriptor source for the renderer.
    [[nodiscard]] const Image& terrain_atlas_image() const noexcept { return atlas_.image; }

private:
    void load_pack_textures(const std::string& root);
    void load_ui_documents(const std::string& root);
    void read_manifest(const std::string& root);

    AtlasBuildResult atlas_;
    BitmapFont font_;
    PackInfo pack_;
    AssetStatistics statistics_;
    std::unordered_map<std::string, Image> textures_;
    std::vector<UiDocument> ui_documents_;
};

}  // namespace obsidian::assets
