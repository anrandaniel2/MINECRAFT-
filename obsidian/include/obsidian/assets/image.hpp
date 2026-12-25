// Image decoding and encoding.
//
// Pack textures ship as PNG, so the client needs a PNG reader with no third-party dependency: a
// small inflate implementation plus the PNG filters, palette handling and 16-bit downconversion.
// Screenshots and golden captures use the writer, which emits stored deflate blocks so captures are
// byte-reproducible across machines.
//
// Not supported, by design: interlaced PNG (Adam7) and 16-bit-per-channel colour precision beyond
// 8 bits. Resource-pack block textures never use either, and rejecting them loudly beats decoding
// them subtly wrong.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "obsidian/base/result.hpp"

namespace obsidian::assets {

struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // Always RGBA8, row-major, top row first.
    std::vector<std::uint8_t> pixels;

    [[nodiscard]] bool empty() const noexcept { return width == 0 || height == 0; }
    [[nodiscard]] const std::uint8_t* at(std::uint32_t x, std::uint32_t y) const;
    [[nodiscard]] std::uint8_t* at(std::uint32_t x, std::uint32_t y);
    [[nodiscard]] std::size_t byte_size() const noexcept { return pixels.size(); }
};

[[nodiscard]] Image create_image(std::uint32_t width, std::uint32_t height,
                                 std::uint32_t fill_rgba = 0x00000000u);

// Decodes a PNG file. Returns Unsupported for interlaced or unsupported colour types.
[[nodiscard]] base::Result<Image> decode_png(const std::uint8_t* data, std::size_t size);
// Encodes RGBA8 as PNG with stored deflate blocks (deterministic bytes).
[[nodiscard]] std::vector<std::uint8_t> encode_png(const Image& image);

// Raw zlib/deflate helper, exposed for tests: round-trips are checked against handcrafted streams.
[[nodiscard]] base::Result<std::vector<std::uint8_t>> inflate_zlib(const std::uint8_t* data,
                                                                 std::size_t size);
[[nodiscard]] std::vector<std::uint8_t> deflate_stored(const std::uint8_t* data, std::size_t size);

// Resampling used when a pack provides a different tile size than the atlas expects.
[[nodiscard]] Image resize_bilinear(const Image& source, std::uint32_t width, std::uint32_t height);
// Copies `source` into `target` at (x, y), clipped to the destination.
void blit(Image& target, const Image& source, std::uint32_t x, std::uint32_t y);

}  // namespace obsidian::assets
