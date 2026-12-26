#include "obsidian/core/assets.hpp"

#include <algorithm>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace obsidian::core {
namespace {

std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) return {};
  stream.seekg(0, std::ios::end);
  const auto end = stream.tellg();
  if (end <= 0) return {};
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(end));
  stream.seekg(0, std::ios::beg);
  stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  if (!stream) return {};
  return bytes;
}

bool safe_relative(const std::filesystem::path& path) {
  if (path.is_absolute()) return false;
  for (const auto& component : path) if (component == "..") return false;
  return true;
}

}  // namespace

Image decode_image(const std::vector<std::uint8_t>& encoded) {
  Image result;
  if (encoded.empty() || encoded.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return result;
  int width = 0, height = 0, channels = 0;
  stbi_uc* pixels = stbi_load_from_memory(encoded.data(), static_cast<int>(encoded.size()),
                                           &width, &height, &channels, STBI_rgb_alpha);
  if (pixels == nullptr || width <= 0 || height <= 0) {
    if (pixels != nullptr) stbi_image_free(pixels);
    return result;
  }
  result.width = static_cast<std::uint32_t>(width);
  result.height = static_cast<std::uint32_t>(height);
  result.channels = static_cast<std::uint32_t>(channels);
  const std::size_t bytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4;
  result.rgba.resize(bytes);
  std::copy_n(pixels, bytes, result.rgba.data());
  stbi_image_free(pixels);
  return result;
}

Image load_image_file(const std::filesystem::path& path) { return decode_image(read_file(path)); }

TextureAtlas::TextureAtlas(std::uint32_t side, std::size_t byte_budget)
    : side_(std::max(1U, side)), byte_budget_(byte_budget) {
  const std::size_t dimension = side_;
  if (dimension > std::numeric_limits<std::size_t>::max() / dimension / 4)
    throw std::length_error("texture atlas dimensions overflow");
  const std::size_t required = dimension * dimension * 4;
  if (required > byte_budget_) throw std::invalid_argument("texture atlas exceeds its byte budget");
  atlas_.width = side_;
  atlas_.height = side_;
  atlas_.channels = 4;
  atlas_.rgba.assign(required, 0);
}

bool TextureAtlas::add(const Image& image, AtlasRect& output, std::uint32_t padding) {
  if (!image.valid() || image.width > side_ || image.height > side_) return false;
  const std::size_t w = static_cast<std::size_t>(image.width) + 2 * static_cast<std::size_t>(padding);
  const std::size_t h = static_cast<std::size_t>(image.height) + 2 * static_cast<std::size_t>(padding);
  if (w > side_ || h > side_) return false;
  if (static_cast<std::size_t>(shelf_x_) + w > side_) {
    shelf_x_ = 0;
    shelf_y_ += shelf_height_;
    shelf_height_ = 0;
  }
  if (static_cast<std::size_t>(shelf_y_) + h > side_) return false;
  const std::size_t required = static_cast<std::size_t>(side_) * side_ * 4;
  if (required > byte_budget_) return false;
  output.x = shelf_x_ + padding;
  output.y = shelf_y_ + padding;
  output.width = image.width;
  output.height = image.height;
  // Address texel centers, not the outer edges of the packed rectangle. This
  // keeps bilinear filtering inside the image and its explicit padding.
  const auto axis_uv = [side = static_cast<float>(side_)](std::uint32_t start, std::uint32_t size) {
    const float low = (static_cast<float>(start) + 0.5f) / side;
    const float high = (static_cast<float>(start + size) - 0.5f) / side;
    return std::pair<float, float>{low, std::max(low, high)};
  };
  const auto [u_min, u_max] = axis_uv(output.x, output.width);
  const auto [v_min, v_max] = axis_uv(output.y, output.height);
  output.uv_min = {u_min, v_min};
  output.uv_max = {u_max, v_max};
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto source = image.rgba.begin() + static_cast<std::size_t>(y) * image.width * 4;
    const auto destination = atlas_.rgba.begin() +
        (static_cast<std::size_t>(output.y + y) * side_ + output.x) * 4;
    std::copy_n(source, static_cast<std::size_t>(image.width) * 4, destination);
  }
  shelf_x_ += w;
  shelf_height_ = std::max<std::size_t>(shelf_height_, h);
  return true;
}

void TextureAtlas::clear() {
  std::fill(atlas_.rgba.begin(), atlas_.rgba.end(), 0);
  shelf_x_ = shelf_y_ = shelf_height_ = 0;
}

AssetManager::AssetManager(std::filesystem::path root) : root_(std::move(root)) {}

bool AssetManager::add_pack(const ResourcePack& pack) {
  if (pack.id.empty() || (pack.root.is_relative() && !safe_relative(pack.root))) return false;
  packs_.push_back(pack);
  std::stable_sort(packs_.begin(), packs_.end(), [](const ResourcePack& a, const ResourcePack& b) {
    if (a.priority != b.priority) return a.priority > b.priority;
    return a.id < b.id;
  });
  return true;
}

void AssetManager::clear_packs() { packs_.clear(); }

std::filesystem::path AssetManager::resolve(const std::string& relative) const {
  const std::filesystem::path relative_path(relative);
  if (!safe_relative(relative_path)) return {};
  if (packs_.empty()) return root_ / relative_path;
  for (const auto& pack : packs_) {
    if (!pack.enabled) continue;
    const auto candidate = pack.root / relative_path;
    std::error_code error;
    if (std::filesystem::is_regular_file(candidate, error)) return candidate;
  }
  return root_ / relative_path;
}

std::vector<std::uint8_t> AssetManager::read(const std::string& relative) {
  const auto path = resolve(relative);
  if (path.empty()) return {};
  auto bytes = read_file(path);
  loaded_bytes_ += bytes.size();
  return bytes;
}

std::string AssetManager::read_text(const std::string& relative) {
  const auto bytes = read(relative);
  return {bytes.begin(), bytes.end()};
}

Image AssetManager::load_image(const std::string& relative) { return decode_image(read(relative)); }

}  // namespace obsidian::core
