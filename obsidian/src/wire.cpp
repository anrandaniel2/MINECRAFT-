#include "obsidian/wire.hpp"

namespace obsidian::wire {

std::optional<std::vector<std::span<const uint8_t>>> splitBatch(std::span<const uint8_t> body) {
    std::vector<std::span<const uint8_t>> packets;
    while (!body.empty()) {
        auto len = readVarU32(body);
        if (!len) return std::nullopt;
        body = body.subspan(len->second);
        if (len->first == 0 || len->first > body.size()) return std::nullopt;
        packets.push_back(body.subspan(0, len->first));
        body = body.subspan(len->first);
    }
    if (packets.empty()) return std::nullopt;
    return packets;
}

} // namespace obsidian::wire
