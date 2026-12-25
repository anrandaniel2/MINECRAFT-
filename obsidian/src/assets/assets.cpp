#include <obsidian/assets/assets.hpp>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <utility>
#include <stb_image.h>
#include <stb_image_write.h>

namespace obsidian::assets {
std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("cannot read asset: " + path.string());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
core::Json read_json(const std::filesystem::path& path) {
    auto data = read_file(path);
    return core::Json::parse({reinterpret_cast<const char*>(data.data()), data.size()});
}
std::vector<std::filesystem::path> roots() {
    std::vector<std::filesystem::path> out;
    if (auto p = std::getenv("OBSIDIAN_ASSETS"))
        out.emplace_back(p);
    out.emplace_back("assets");
    out.emplace_back("../assets");
    out.emplace_back("../../assets");
#ifdef OBSIDIAN_SOURCE_ASSETS
    out.emplace_back(OBSIDIAN_SOURCE_ASSETS);
#endif
    return out;
}
std::optional<std::filesystem::path> find(std::string_view name) {
    for (const auto& root : roots()) {
        auto p = root / std::filesystem::path(name);
        if (std::filesystem::is_regular_file(p))
            return p;
    }
    return {};
}
std::filesystem::path require(std::string_view name) {
    if (auto p = find(name))
        return *p;
    throw std::runtime_error("missing Obsidian asset: " + std::string(name) +
                             " (set OBSIDIAN_ASSETS to the Cinnabar assets directory)");
}
std::optional<Image> decode_image(std::span<const std::uint8_t> data) {
    int x{}, y{}, channels{};
    auto p =
        stbi_load_from_memory(data.data(), static_cast<int>(data.size()), &x, &y, &channels, 4);
    if (!p)
        return {};
    Image image{x, y, {p, p + static_cast<std::size_t>(x) * y * 4}};
    stbi_image_free(p);
    return image;
}
std::optional<Image> load_image(const std::filesystem::path& path) {
    auto data = read_file(path);
    return decode_image(data);
}
void write_png(const std::filesystem::path& path, const Image& image) {
    if (!path.parent_path().empty())
        std::filesystem::create_directories(path.parent_path());
    if (!stbi_write_png(path.string().c_str(), image.width, image.height, 4, image.rgba.data(),
                        image.width * 4))
        throw std::runtime_error("cannot write PNG: " + path.string());
}
} // namespace obsidian::assets
