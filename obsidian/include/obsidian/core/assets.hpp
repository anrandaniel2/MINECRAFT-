#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

#include "obsidian/core/math.hpp"

namespace obsidian::core {

struct Image {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t channels = 0;
  std::vector<std::uint8_t> rgba;
  bool valid() const {
    if (width == 0 || height == 0) return false;
    const std::size_t w = width, h = height;
    return w <= std::numeric_limits<std::size_t>::max() / h / 4 &&
           rgba.size() == w * h * 4;
  }
};

Image decode_image(const std::vector<std::uint8_t>& encoded);
Image load_image_file(const std::filesystem::path& path);

struct AtlasRect {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  Vec2 uv_min{};
  Vec2 uv_max{1.0f, 1.0f};
};

class TextureAtlas {
 public:
  explicit TextureAtlas(std::uint32_t side = 1024, std::size_t byte_budget = 128 * 1024 * 1024);
  bool add(const Image& image, AtlasRect& output, std::uint32_t padding = 1);
  const Image& image() const { return atlas_; }
  std::size_t bytes() const { return atlas_.rgba.size(); }
  std::size_t budget() const { return byte_budget_; }
  void clear();

 private:
  std::uint32_t side_;
  std::size_t byte_budget_;
  Image atlas_;
  std::uint32_t shelf_x_ = 0;
  std::uint32_t shelf_y_ = 0;
  std::uint32_t shelf_height_ = 0;
};

struct ResourcePack {
  std::string id;
  std::string name;
  std::filesystem::path root;
  bool enabled = true;
  std::uint32_t priority = 0;
};

class AssetManager {
 public:
  explicit AssetManager(std::filesystem::path root = {});
  void set_root(std::filesystem::path root) { root_ = std::move(root); }
  const std::filesystem::path& root() const { return root_; }
  bool add_pack(const ResourcePack& pack);
  void clear_packs();
  const std::vector<ResourcePack>& packs() const { return packs_; }
  std::filesystem::path resolve(const std::string& relative) const;
  std::vector<std::uint8_t> read(const std::string& relative);
  std::string read_text(const std::string& relative);
  Image load_image(const std::string& relative);
  std::size_t loaded_bytes() const { return loaded_bytes_; }

 private:
  std::filesystem::path root_;
  std::vector<ResourcePack> packs_;
  std::size_t loaded_bytes_ = 0;
};

}  // namespace obsidian::core
