#include <obsidian/core/sha256.hpp>

#include <algorithm>
#include <stdexcept>

namespace obsidian::core {
namespace {
constexpr std::uint32_t k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
std::uint32_t rotate(std::uint32_t v, int n) {
    return (v >> n) | (v << (32 - n));
}
void block(std::array<std::uint32_t, 8>& h, const std::uint8_t* data) {
    std::uint32_t w[64]{};
    for (int i = 0; i < 16; ++i)
        w[i] = (std::uint32_t(data[i * 4]) << 24) | (std::uint32_t(data[i * 4 + 1]) << 16) |
               (std::uint32_t(data[i * 4 + 2]) << 8) | data[i * 4 + 3];
    for (int i = 16; i < 64; ++i) {
        auto a = w[i - 15], b = w[i - 2];
        w[i] = w[i - 16] + (rotate(a, 7) ^ rotate(a, 18) ^ (a >> 3)) + w[i - 7] +
               (rotate(b, 17) ^ rotate(b, 19) ^ (b >> 10));
    }
    auto [a, b, c, d, e, f, g, hv] = h;
    for (int i = 0; i < 64; ++i) {
        auto t1 = hv + (rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25)) + ((e & f) ^ (~e & g)) +
                  k[i] + w[i];
        auto t2 = (rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hv = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hv;
}
int base64_value(char c) {
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+')
        return 62;
    if (c == '/')
        return 63;
    return -1;
}
} // namespace
std::array<std::uint8_t, 32> sha256(std::span<const std::uint8_t> bytes) {
    std::array<std::uint32_t, 8> h{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::size_t pos = 0;
    for (; pos + 64 <= bytes.size(); pos += 64)
        block(h, bytes.data() + pos);
    std::array<std::uint8_t, 128> tail{};
    const auto remaining = bytes.size() - pos;
    if (remaining)
        std::copy_n(bytes.data() + pos, remaining, tail.data());
    tail[remaining] = 0x80;
    const auto end = remaining < 56 ? 64 : 128;
    const auto length = static_cast<std::uint64_t>(bytes.size()) * 8;
    for (int i = 0; i < 8; ++i)
        tail[end - 1 - i] = static_cast<std::uint8_t>(length >> (8 * i));
    block(h, tail.data());
    if (end == 128)
        block(h, tail.data() + 64);
    std::array<std::uint8_t, 32> out{};
    for (int i = 0; i < 32; ++i)
        out[i] = static_cast<std::uint8_t>(h[i / 4] >> (24 - (i % 4) * 8));
    return out;
}
std::string hex(std::span<const std::uint8_t> bytes) {
    constexpr char chars[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (auto b : bytes) {
        out += chars[b >> 4];
        out += chars[b & 15];
    }
    return out;
}
std::vector<std::uint8_t> base64_decode(std::string_view value) {
    if (value.size() % 4)
        throw std::runtime_error("invalid standard base64 length");
    std::vector<std::uint8_t> out;
    unsigned buffer = 0;
    int bits = 0;
    bool padded = false;
    std::size_t padding = 0;
    for (char c : value) {
        if (c == '=') {
            if (bits != 2 && bits != 4)
                throw std::runtime_error("invalid base64 padding");
            padded = true;
            ++padding;
            if (padding > 2)
                throw std::runtime_error("invalid base64 padding");
            continue;
        }
        if (padded)
            throw std::runtime_error("base64 data after padding");
        const auto v = base64_value(c);
        if (v < 0)
            throw std::runtime_error("invalid standard base64");
        buffer = (buffer << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((buffer >> bits) & 255));
        }
    }
    if (bits && (buffer & ((1 << bits) - 1)))
        throw std::runtime_error("nonzero base64 padding bits");
    return out;
}
} // namespace obsidian::core
