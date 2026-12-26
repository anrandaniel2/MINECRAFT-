#include "obsidian/assets/image.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <cmath>
#include <cstring>

namespace obsidian::assets {
namespace {

constexpr std::uint32_t kCrcTableSeed = 0xffffffffu;

std::array<std::uint32_t, 256> make_crc_table() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t index = 0; index < 256; ++index) {
        std::uint32_t entry = index;
        for (int bit = 0; bit < 8; ++bit) {
            entry = (entry & 1u) != 0u ? 0xedb88320u ^ (entry >> 1u) : entry >> 1u;
        }
        table[index] = entry;
    }
    return table;
}

const std::array<std::uint32_t, 256>& crc_table() {
    static const std::array<std::uint32_t, 256> table = make_crc_table();
    return table;
}

std::uint32_t crc32(const std::uint8_t* data, std::size_t size, std::uint32_t crc = kCrcTableSeed) {
    const auto& table = crc_table();
    for (std::size_t index = 0; index < size; ++index) {
        crc = table[(crc ^ data[index]) & 0xffu] ^ (crc >> 8u);
    }
    return crc;
}

std::uint32_t adler32(const std::uint8_t* data, std::size_t size) {
    std::uint32_t a = 1;
    std::uint32_t b = 0;
    for (std::size_t index = 0; index < size; ++index) {
        a = (a + data[index]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16u) | a;
}

// --- inflate --------------------------------------------------------------------------------

class BitReader {
public:
    BitReader(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

    [[nodiscard]] bool read_bits(int count, std::uint32_t& out) {
        std::uint32_t value = 0;
        for (int index = 0; index < count; ++index) {
            if (bit_position_ >= size_ * 8u) {
                return false;
            }
            const std::size_t byte_index = bit_position_ >> 3u;
            const int bit_index = static_cast<int>(bit_position_ & 7u);
            const std::uint32_t bit = (data_[byte_index] >> bit_index) & 1u;
            value |= bit << index;
            ++bit_position_;
        }
        out = value;
        return true;
    }

    void align_to_byte() { bit_position_ = (bit_position_ + 7u) & ~std::size_t{7u}; }

    [[nodiscard]] std::size_t bit_position() const noexcept { return bit_position_; }
    void set_bit_position(std::size_t position) noexcept { bit_position_ = position; }

private:
    const std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t bit_position_ = 0;
};

// Canonical Huffman table in the "counts + symbols" form from RFC 1951.
struct HuffmanTable {
    std::array<std::uint16_t, 16> counts{};
    std::vector<std::uint16_t> symbols;

    [[nodiscard]] bool decode(BitReader& reader, std::uint32_t& out) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int length = 1; length <= 15; ++length) {
            std::uint32_t bit = 0;
            if (!reader.read_bits(1, bit)) {
                return false;
            }
            code |= static_cast<int>(bit);
            const int count = counts[static_cast<std::size_t>(length)];
            if (code - count < first) {
                out = symbols[static_cast<std::size_t>(index + (code - first))];
                return true;
            }
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

bool build_huffman(const std::vector<std::uint8_t>& lengths, HuffmanTable& table) {
    table.counts.fill(0);
    for (const std::uint8_t length : lengths) {
        if (length > 15) {
            return false;
        }
        ++table.counts[length];
    }
    // A code that uses every possible pattern cannot be a prefix code; the canonical construction
    // leaves no room for it.
    int left = 1;
    for (int length = 1; length <= 15; ++length) {
        left <<= 1;
        left -= table.counts[static_cast<std::size_t>(length)];
        if (left < 0) {
            return false;
        }
    }
    std::array<std::uint16_t, 16> offsets{};
    for (std::size_t length = 1; length < 16; ++length) {
        offsets[length] = static_cast<std::uint16_t>(offsets[length - 1] + table.counts[length - 1]);
    }
    table.symbols.assign(lengths.size(), 0);
    for (std::size_t symbol = 0; symbol < lengths.size(); ++symbol) {
        if (lengths[symbol] != 0) {
            table.symbols[offsets[lengths[symbol]]++] = static_cast<std::uint16_t>(symbol);
        }
    }
    return true;
}

constexpr std::array<int, 29> kLengthBase{3,  4,  5,  6,  7,  8,  9,  10, 11,  13,
                                          15, 17, 19, 23, 27, 31, 35, 43, 51,  59,
                                          67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<int, 29> kLengthExtra{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                           2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::array<int, 30> kDistanceBase{1,    2,    3,    4,    5,    7,     9,     13,
                                            17,   25,   33,   49,   65,   97,    129,   193,
                                            257,  385,  513,  769,  1025, 1537,  2049,  3073,
                                            4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::array<int, 30> kDistanceExtra{0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                             6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool inflate_block_data(BitReader& reader, const HuffmanTable& literals,
                        const HuffmanTable& distances, std::vector<std::uint8_t>& out) {
    for (;;) {
        std::uint32_t symbol = 0;
        if (!literals.decode(reader, symbol)) {
            return false;
        }
        if (symbol < 256) {
            out.push_back(static_cast<std::uint8_t>(symbol));
            continue;
        }
        if (symbol == 256) {
            return true;
        }
        const std::size_t length_index = symbol - 257u;
        if (length_index >= kLengthBase.size()) {
            return false;
        }
        std::uint32_t extra = 0;
        if (kLengthExtra[length_index] != 0) {
            if (!reader.read_bits(kLengthExtra[length_index], extra)) {
                return false;
            }
        }
        const int length = kLengthBase[length_index] + static_cast<int>(extra);

        std::uint32_t distance_symbol = 0;
        if (!distances.decode(reader, distance_symbol)) {
            return false;
        }
        if (distance_symbol >= kDistanceBase.size()) {
            return false;
        }
        std::uint32_t distance_extra = 0;
        if (kDistanceExtra[distance_symbol] != 0) {
            if (!reader.read_bits(kDistanceExtra[distance_symbol], distance_extra)) {
                return false;
            }
        }
        const int distance = kDistanceBase[distance_symbol] + static_cast<int>(distance_extra);
        if (distance <= 0 || static_cast<std::size_t>(distance) > out.size()) {
            return false;
        }
        const std::size_t start = out.size() - static_cast<std::size_t>(distance);
        for (int index = 0; index < length; ++index) {
            out.push_back(out[start + static_cast<std::size_t>(index)]);
        }
        if (out.size() > (1u << 27u)) {
            return false;  // 128 MiB guard against a malformed stream
        }
    }
}

base::Result<std::vector<std::uint8_t>> inflate_raw(const std::uint8_t* data, std::size_t size) {
    BitReader reader(data, size);
    std::vector<std::uint8_t> out;
    out.reserve(size * 4);

    HuffmanTable fixed_literals;
    HuffmanTable fixed_distances;
    {
        std::vector<std::uint8_t> literal_lengths(288, 0);
        for (int index = 0; index < 144; ++index) {
            literal_lengths[static_cast<std::size_t>(index)] = 8;
        }
        for (int index = 144; index < 256; ++index) {
            literal_lengths[static_cast<std::size_t>(index)] = 9;
        }
        for (int index = 256; index < 280; ++index) {
            literal_lengths[static_cast<std::size_t>(index)] = 7;
        }
        for (int index = 280; index < 288; ++index) {
            literal_lengths[static_cast<std::size_t>(index)] = 8;
        }
        if (!build_huffman(literal_lengths, fixed_literals)) {
            return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                           "invalid fixed literal table"};
        }
        std::vector<std::uint8_t> distance_lengths(30, 5);
        if (!build_huffman(distance_lengths, fixed_distances)) {
            return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                           "invalid fixed distance table"};
        }
    }

    for (;;) {
        std::uint32_t final_block = 0;
        std::uint32_t type = 0;
        if (!reader.read_bits(1, final_block) || !reader.read_bits(2, type)) {
            return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                           "truncated deflate header"};
        }
        if (type == 0) {
            reader.align_to_byte();
            const std::size_t byte_offset = reader.bit_position() >> 3u;
            if (byte_offset + 4 > size) {
                return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                               "truncated stored block"};
            }
            const std::uint32_t length = static_cast<std::uint32_t>(data[byte_offset]) |
                                         (static_cast<std::uint32_t>(data[byte_offset + 1]) << 8u);
            const std::size_t payload = byte_offset + 4;
            if (payload + length > size) {
                return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                               "stored block overruns input"};
            }
            out.insert(out.end(), data + payload, data + payload + length);
            reader.set_bit_position((payload + length) * 8u);
        } else if (type == 1) {
            if (!inflate_block_data(reader, fixed_literals, fixed_distances, out)) {
                return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                               "invalid fixed-huffman block"};
            }
        } else if (type == 2) {
            std::uint32_t literal_count = 0;
            std::uint32_t distance_count = 0;
            std::uint32_t code_count = 0;
            if (!reader.read_bits(5, literal_count) || !reader.read_bits(5, distance_count) ||
                !reader.read_bits(4, code_count)) {
                return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                               "truncated dynamic header"};
            }
            literal_count += 257u;
            distance_count += 1u;
            code_count += 4u;
            if (literal_count > 286u || distance_count > 30u) {
                return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                               "invalid dynamic counts"};
            }
            constexpr std::array<int, 19> kOrder{16, 17, 18, 0, 8, 7, 9, 6, 10, 5,
                                                 11, 4, 12, 3, 13, 2, 14, 1, 15};
            std::vector<std::uint8_t> code_lengths(19, 0);
            for (std::uint32_t index = 0; index < code_count; ++index) {
                std::uint32_t length = 0;
                if (!reader.read_bits(3, length)) {
                    return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                                   "truncated code lengths"};
                }
                code_lengths[static_cast<std::size_t>(kOrder[index])] =
                    static_cast<std::uint8_t>(length);
            }
            HuffmanTable code_table;
            if (!build_huffman(code_lengths, code_table)) {
                return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                               "invalid code-length table"};
            }
            std::vector<std::uint8_t> lengths;
            lengths.reserve(literal_count + distance_count);
            while (lengths.size() < literal_count + distance_count) {
                std::uint32_t symbol = 0;
                if (!code_table.decode(reader, symbol)) {
                    return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                                   "invalid code-length symbol"};
                }
                if (symbol < 16) {
                    lengths.push_back(static_cast<std::uint8_t>(symbol));
                    continue;
                }
                std::uint32_t repeat = 0;
                std::uint8_t value = 0;
                if (symbol == 16) {
                    if (lengths.empty() || !reader.read_bits(2, repeat)) {
                        return base::Result<std::vector<std::uint8_t>>{
                            base::ErrorCode::Parse, "invalid repeat"};
                    }
                    value = lengths.back();
                    repeat += 3;
                } else if (symbol == 17) {
                    if (!reader.read_bits(3, repeat)) {
                        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                                       "invalid repeat"};
                    }
                    repeat += 3;
                } else if (symbol == 18) {
                    if (!reader.read_bits(7, repeat)) {
                        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                                       "invalid repeat"};
                    }
                    repeat += 11;
                } else {
                    return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                                   "invalid repeat symbol"};
                }
                lengths.insert(lengths.end(), repeat, value);
            }
            std::vector<std::uint8_t> literal_lengths(lengths.begin(),
                                                      lengths.begin() + literal_count);
            std::vector<std::uint8_t> distance_lengths(lengths.begin() + literal_count,
                                                       lengths.end());
            HuffmanTable literals;
            HuffmanTable distances;
            if (!build_huffman(literal_lengths, literals) ||
                !build_huffman(distance_lengths, distances)) {
                return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                               "invalid huffman tables"};
            }
            if (!inflate_block_data(reader, literals, distances, out)) {
                return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                               "invalid dynamic block"};
            }
        } else {
            return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                           "reserved deflate block type"};
        }
        if (final_block != 0) {
            break;
        }
    }
    return out;
}

std::uint32_t read_u32_be(const std::uint8_t* data) {
    return (static_cast<std::uint32_t>(data[0]) << 24u) |
           (static_cast<std::uint32_t>(data[1]) << 16u) |
           (static_cast<std::uint32_t>(data[2]) << 8u) | static_cast<std::uint32_t>(data[3]);
}

int paeth(int a, int b, int c) {
    const int p = a + b - c;
    const int pa = std::abs(p - a);
    const int pb = std::abs(p - b);
    const int pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) {
        return a;
    }
    return pb <= pc ? b : c;
}

}  // namespace

const std::uint8_t* Image::at(std::uint32_t x, std::uint32_t y) const {
    return pixels.data() + (static_cast<std::size_t>(y) * width + x) * 4u;
}

std::uint8_t* Image::at(std::uint32_t x, std::uint32_t y) {
    return pixels.data() + (static_cast<std::size_t>(y) * width + x) * 4u;
}

Image create_image(std::uint32_t width, std::uint32_t height, std::uint32_t fill_rgba) {
    Image image;
    image.width = width;
    image.height = height;
    image.pixels.resize(static_cast<std::size_t>(width) * height * 4u);
    for (std::size_t index = 0; index < image.pixels.size(); index += 4) {
        image.pixels[index] = static_cast<std::uint8_t>((fill_rgba >> 24u) & 0xffu);
        image.pixels[index + 1] = static_cast<std::uint8_t>((fill_rgba >> 16u) & 0xffu);
        image.pixels[index + 2] = static_cast<std::uint8_t>((fill_rgba >> 8u) & 0xffu);
        image.pixels[index + 3] = static_cast<std::uint8_t>(fill_rgba & 0xffu);
    }
    return image;
}

base::Result<std::vector<std::uint8_t>> inflate_zlib(const std::uint8_t* data, std::size_t size) {
    if (size < 6) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                       "zlib stream too short"};
    }
    const std::uint8_t method = data[0];
    const std::uint8_t flags = data[1];
    if ((method & 0x0fu) != 8u || ((static_cast<std::uint32_t>(method) << 8u) + flags) % 31u != 0u) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                       "invalid zlib header"};
    }
    auto result = inflate_raw(data + 2, size - 6);
    if (!result) {
        return result;
    }
    const std::uint32_t expected = read_u32_be(data + size - 4);
    const std::uint32_t actual = adler32(result.value().data(), result.value().size());
    if (expected != actual) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Parse,
                                                       "zlib adler32 mismatch"};
    }
    return result;
}

std::vector<std::uint8_t> deflate_stored(const std::uint8_t* data, std::size_t size) {
    std::vector<std::uint8_t> out;
    constexpr std::size_t kMaxBlock = 65535;
    std::size_t offset = 0;
    out.push_back(0x78);
    out.push_back(0x01);
    do {
        const std::size_t chunk = std::min(kMaxBlock, size - offset);
        const bool last = offset + chunk >= size;
        out.push_back(last ? 1u : 0u);
        out.push_back(static_cast<std::uint8_t>(chunk & 0xffu));
        out.push_back(static_cast<std::uint8_t>((chunk >> 8u) & 0xffu));
        out.push_back(static_cast<std::uint8_t>(~chunk & 0xffu));
        out.push_back(static_cast<std::uint8_t>((~chunk >> 8u) & 0xffu));
        out.insert(out.end(), data + offset, data + offset + chunk);
        offset += chunk;
    } while (offset < size);
    const std::uint32_t checksum = adler32(data, size);
    out.push_back(static_cast<std::uint8_t>((checksum >> 24u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((checksum >> 16u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((checksum >> 8u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(checksum & 0xffu));
    return out;
}

base::Result<Image> decode_png(const std::uint8_t* data, std::size_t size) {
    static constexpr std::array<std::uint8_t, 8> kSignature{0x89u, 0x50u, 0x4eu, 0x47u,
                                                            0x0du, 0x0au, 0x1au, 0x0au};
    if (size < 8 || !std::equal(kSignature.begin(), kSignature.end(), data)) {
        return base::Result<Image>{base::ErrorCode::Parse, "not a PNG"};
    }
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint8_t bit_depth = 0;
    std::uint8_t colour_type = 0;
    bool interlaced = false;
    std::vector<std::uint8_t> palette;
    std::vector<std::uint8_t> palette_alpha;
    std::vector<std::uint8_t> compressed;

    std::size_t offset = 8;
    while (offset + 8 <= size) {
        const std::uint32_t length = read_u32_be(data + offset);
        const std::string type(reinterpret_cast<const char*>(data + offset + 4), 4);
        offset += 8;
        if (offset + length + 4 > size) {
            return base::Result<Image>{base::ErrorCode::Parse, "truncated PNG chunk"};
        }
        const std::uint8_t* chunk = data + offset;
        if (type == "IHDR") {
            if (length < 13) {
                return base::Result<Image>{base::ErrorCode::Parse, "short IHDR"};
            }
            width = read_u32_be(chunk);
            height = read_u32_be(chunk + 4);
            bit_depth = chunk[8];
            colour_type = chunk[9];
            if (chunk[10] != 0 || chunk[11] != 0) {
                return base::Result<Image>{base::ErrorCode::Unsupported,
                                           "only deflate PNG compression is supported"};
            }
            interlaced = chunk[12] != 0;
        } else if (type == "PLTE") {
            palette.assign(chunk, chunk + length);
        } else if (type == "tRNS") {
            palette_alpha.assign(chunk, chunk + length);
        } else if (type == "IDAT") {
            compressed.insert(compressed.end(), chunk, chunk + length);
        } else if (type == "IEND") {
            break;
        }
        offset += length + 4;
    }

    if (width == 0 || height == 0) {
        return base::Result<Image>{base::ErrorCode::Parse, "missing IHDR"};
    }
    if (interlaced) {
        return base::Result<Image>{base::ErrorCode::Unsupported, "interlaced PNG is not supported"};
    }
    if (bit_depth != 8) {
        return base::Result<Image>{base::ErrorCode::Unsupported, "only 8-bit PNG is supported"};
    }
    int channels = 0;
    switch (colour_type) {
        case 0: channels = 1; break;
        case 2: channels = 3; break;
        case 3: channels = 1; break;
        case 4: channels = 2; break;
        case 6: channels = 4; break;
        default:
            return base::Result<Image>{base::ErrorCode::Unsupported, "unknown PNG colour type"};
    }
    auto raw = inflate_zlib(compressed.data(), compressed.size());
    if (!raw) {
        return raw.error().code() == base::ErrorCode::Parse
                   ? base::Result<Image>{base::ErrorCode::Parse, "corrupt PNG image data"}
                   : base::Result<Image>{raw.error()};
    }
    const std::size_t stride = static_cast<std::size_t>(width) * static_cast<std::size_t>(channels);
    const std::size_t expected = (stride + 1u) * height;
    if (raw.value().size() < expected) {
        return base::Result<Image>{base::ErrorCode::Parse, "PNG image data too short"};
    }

    // Un-filter in place, one scanline at a time.
    std::vector<std::uint8_t> pixels(stride * height);
    const std::uint8_t* source = raw.value().data();
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint8_t filter = source[y * (stride + 1u)];
        const std::uint8_t* line = source + y * (stride + 1u) + 1u;
        std::uint8_t* target = pixels.data() + static_cast<std::size_t>(y) * stride;
        const std::uint8_t* previous =
            y == 0 ? nullptr : pixels.data() + static_cast<std::size_t>(y - 1) * stride;
        for (std::size_t x = 0; x < stride; ++x) {
            const int raw_value = line[x];
            const int left = x >= static_cast<std::size_t>(channels)
                                 ? target[x - static_cast<std::size_t>(channels)]
                                 : 0;
            const int up = previous == nullptr ? 0 : previous[x];
            const int up_left = (previous != nullptr && x >= static_cast<std::size_t>(channels))
                                    ? previous[x - static_cast<std::size_t>(channels)]
                                    : 0;
            int value = raw_value;
            switch (filter) {
                case 0: break;
                case 1: value += left; break;
                case 2: value += up; break;
                case 3: value += (left + up) / 2; break;
                case 4: value += paeth(left, up, up_left); break;
                default:
                    return base::Result<Image>{base::ErrorCode::Parse, "unknown PNG filter"};
            }
            target[x] = static_cast<std::uint8_t>(value & 0xff);
        }
    }

    Image image = create_image(width, height, 0x00000000u);
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint8_t* line = pixels.data() + static_cast<std::size_t>(y) * stride;
        for (std::uint32_t x = 0; x < width; ++x) {
            std::uint8_t* out = image.at(x, y);
            const std::uint8_t* texel =
                line + static_cast<std::size_t>(x) * static_cast<std::size_t>(channels);
            switch (colour_type) {
                case 0:
                    out[0] = out[1] = out[2] = texel[0];
                    out[3] = 255;
                    break;
                case 2:
                    out[0] = texel[0];
                    out[1] = texel[1];
                    out[2] = texel[2];
                    out[3] = 255;
                    break;
                case 3: {
                    const std::size_t index = texel[0];
                    if (index * 3u + 2u >= palette.size()) {
                        return base::Result<Image>{base::ErrorCode::Parse,
                                                   "PNG palette index out of range"};
                    }
                    out[0] = palette[index * 3u];
                    out[1] = palette[index * 3u + 1u];
                    out[2] = palette[index * 3u + 2u];
                    out[3] = index < palette_alpha.size() ? palette_alpha[index] : 255;
                    break;
                }
                case 4:
                    out[0] = out[1] = out[2] = texel[0];
                    out[3] = texel[1];
                    break;
                default:
                    out[0] = texel[0];
                    out[1] = texel[1];
                    out[2] = texel[2];
                    out[3] = texel[3];
                    break;
            }
        }
    }
    return image;
}

std::vector<std::uint8_t> encode_png(const Image& image) {
    std::vector<std::uint8_t> out{0x89u, 0x50u, 0x4eu, 0x47u, 0x0du, 0x0au, 0x1au, 0x0au};
    auto put_u32 = [](std::vector<std::uint8_t>& buffer, std::uint32_t value) {
        buffer.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
        buffer.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
        buffer.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
        buffer.push_back(static_cast<std::uint8_t>(value & 0xffu));
    };
    auto put_chunk = [&](const char* type, const std::vector<std::uint8_t>& payload) {
        put_u32(out, static_cast<std::uint32_t>(payload.size()));
        const std::size_t start = out.size();
        out.insert(out.end(), type, type + 4);
        out.insert(out.end(), payload.begin(), payload.end());
        const std::uint32_t crc = crc32(out.data() + start, out.size() - start) ^ kCrcTableSeed;
        put_u32(out, crc);
    };

    std::vector<std::uint8_t> header;
    put_u32(header, image.width);
    put_u32(header, image.height);
    header.push_back(8);  // bit depth
    header.push_back(6);  // RGBA
    header.push_back(0);
    header.push_back(0);
    header.push_back(0);
    put_chunk("IHDR", header);

    std::vector<std::uint8_t> scanlines;
    scanlines.reserve((static_cast<std::size_t>(image.width) * 4u + 1u) * image.height);
    for (std::uint32_t y = 0; y < image.height; ++y) {
        scanlines.push_back(0);  // no filter: byte-reproducible output
        const std::uint8_t* row = image.pixels.data() + static_cast<std::size_t>(y) * image.width * 4u;
        scanlines.insert(scanlines.end(), row, row + static_cast<std::size_t>(image.width) * 4u);
    }
    put_chunk("IDAT", deflate_stored(scanlines.data(), scanlines.size()));
    put_chunk("IEND", {});
    return out;
}

Image resize_bilinear(const Image& source, std::uint32_t width, std::uint32_t height) {
    if (source.empty() || width == 0 || height == 0) {
        return Image{};
    }
    Image target = create_image(width, height, 0x00000000u);
    for (std::uint32_t y = 0; y < height; ++y) {
        const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(source.height) /
                         static_cast<float>(height) - 0.5f;
        const auto y0 = static_cast<std::uint32_t>(
            std::clamp(static_cast<int>(fy), 0, static_cast<int>(source.height) - 1));
        const auto y1 = std::min(y0 + 1u, source.height - 1u);
        const float ty = std::clamp(fy - std::floor(fy), 0.0f, 1.0f);
        for (std::uint32_t x = 0; x < width; ++x) {
            const float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(source.width) /
                             static_cast<float>(width) - 0.5f;
            const auto x0 = static_cast<std::uint32_t>(
                std::clamp(static_cast<int>(fx), 0, static_cast<int>(source.width) - 1));
            const auto x1 = std::min(x0 + 1u, source.width - 1u);
            const float tx = std::clamp(fx - std::floor(fx), 0.0f, 1.0f);
            const std::uint8_t* p00 = source.at(x0, y0);
            const std::uint8_t* p10 = source.at(x1, y0);
            const std::uint8_t* p01 = source.at(x0, y1);
            const std::uint8_t* p11 = source.at(x1, y1);
            std::uint8_t* out = target.at(x, y);
            for (int channel = 0; channel < 4; ++channel) {
                const float top = static_cast<float>(p00[channel]) * (1.0f - tx) +
                                  static_cast<float>(p10[channel]) * tx;
                const float bottom = static_cast<float>(p01[channel]) * (1.0f - tx) +
                                     static_cast<float>(p11[channel]) * tx;
                const float value = top * (1.0f - ty) + bottom * ty;
                out[channel] = static_cast<std::uint8_t>(std::clamp(value, 0.0f, 255.0f) + 0.5f);
            }
        }
    }
    return target;
}

void blit(Image& target, const Image& source, std::uint32_t x, std::uint32_t y) {
    if (source.empty() || target.empty()) {
        return;
    }
    const std::uint32_t copy_width = std::min(source.width, target.width - std::min(x, target.width));
    const std::uint32_t copy_height =
        std::min(source.height, target.height - std::min(y, target.height));
    for (std::uint32_t row = 0; row < copy_height; ++row) {
        std::memcpy(target.at(x, y + row), source.at(0, row),
                    static_cast<std::size_t>(copy_width) * 4u);
    }
}

}  // namespace obsidian::assets
