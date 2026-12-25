// SHA-256 (FIPS 180-4) for deriving length-safe endpoint names.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace obsidian::support {

using Sha256Digest = std::array<std::uint8_t, 32>;

// Hashes `data` in one call. Pure function; no allocation.
[[nodiscard]] Sha256Digest sha256(std::span<const std::byte> data) noexcept;

// Lowercase hexadecimal rendering of a digest.
[[nodiscard]] std::string to_hex(const Sha256Digest& digest);

}  // namespace obsidian::support
