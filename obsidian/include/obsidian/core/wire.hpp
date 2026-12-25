#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace obsidian::core {

using Bytes = std::vector<std::uint8_t>;
struct WireError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct VarUint {
    std::uint32_t value;
    std::size_t size;
};
[[nodiscard]] std::optional<VarUint> varuint(std::span<const std::uint8_t> data);
void append_varuint(Bytes& out, std::uint32_t value);
[[nodiscard]] std::uint32_t big32(std::span<const std::uint8_t> data);
[[nodiscard]] std::uint32_t little32(std::span<const std::uint8_t> data);
void append_big32(Bytes& out, std::uint32_t value);
void append_little32(Bytes& out, std::uint32_t value);
[[nodiscard]] Bytes frame(std::span<const std::uint8_t> payload, std::size_t maximum);
[[nodiscard]] std::size_t frame_length(std::span<const std::uint8_t> header, std::size_t maximum);
[[nodiscard]] std::string_view as_text(std::span<const std::uint8_t> bytes);

class Reader {
  public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    [[nodiscard]] std::size_t position() const {
        return offset_;
    }
    [[nodiscard]] std::size_t remaining() const {
        return bytes_.size() - offset_;
    }
    [[nodiscard]] std::span<const std::uint8_t> rest() const {
        return bytes_.subspan(offset_);
    }
    [[nodiscard]] std::uint8_t byte();
    [[nodiscard]] std::uint16_t u16();
    [[nodiscard]] std::uint32_t u32();
    [[nodiscard]] std::uint64_t u64();
    [[nodiscard]] float f32();
    [[nodiscard]] double f64();
    [[nodiscard]] std::uint32_t var32();
    [[nodiscard]] std::int32_t zigzag32();
    [[nodiscard]] std::uint64_t var64();
    [[nodiscard]] std::int64_t zigzag64();
    [[nodiscard]] std::span<const std::uint8_t> take(std::size_t count);
    [[nodiscard]] std::string_view string();
    void skip(std::size_t count);

  private:
    std::span<const std::uint8_t> bytes_;
    std::size_t offset_{};
};

} // namespace obsidian::core
