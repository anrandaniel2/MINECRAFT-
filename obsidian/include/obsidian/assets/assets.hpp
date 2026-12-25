#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <obsidian/core/json.hpp>

namespace obsidian::assets {

struct Image {
    int width{}, height{};
    std::vector<std::uint8_t> rgba;
};
[[nodiscard]] std::optional<Image> load_image(const std::filesystem::path& path);
[[nodiscard]] std::optional<Image> decode_image(std::span<const std::uint8_t> data);
[[nodiscard]] std::vector<std::uint8_t> read_file(const std::filesystem::path& path);
[[nodiscard]] core::Json read_json(const std::filesystem::path& path);
[[nodiscard]] std::vector<std::filesystem::path> roots();
[[nodiscard]] std::optional<std::filesystem::path> find(std::string_view name);
[[nodiscard]] std::filesystem::path require(std::string_view name);
void write_png(const std::filesystem::path& path, const Image& image);

} // namespace obsidian::assets
