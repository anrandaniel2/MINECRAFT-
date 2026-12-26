// Session and control wire format.
//
// This is the client half of the bridge the Go core already speaks: a 4-byte big-endian length
// prefix, then a frame whose first byte is the kind. The JSON payloads are the same serde
// structures the core writes, field for field, so nothing about the core has to change to serve this
// client. Keeping the codec byte-exact is what makes the two implementations interchangeable, and
// `net_tests.cpp` pins it against vectors captured from the reference client.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "obsidian/base/json.hpp"
#include "obsidian/base/result.hpp"

namespace obsidian::net {

// Frame kinds. Values are protocol constants, not an enum we get to renumber.
inline constexpr std::uint8_t kKindConnect = 1;
inline constexpr std::uint8_t kKindBatch = 2;
inline constexpr std::uint8_t kKindHandoff = 3;
inline constexpr std::uint8_t kKindPackData = 4;
inline constexpr std::uint8_t kKindTransfer = 5;
inline constexpr std::uint8_t kKindDisconnect = 6;

// 64 MiB, matching MAX_FRAME_LEN in the core and the reference client.
inline constexpr std::uint32_t kMaxFrameLen = 67108864u;
// Control-channel frames are JSON-RPC and much smaller.
inline constexpr std::uint32_t kMaxControlFrameLen = 65536u;

// Unsigned LEB128, the varint the batch framing uses.
void put_varuint32(std::vector<std::uint8_t>& out, std::uint32_t value);
[[nodiscard]] base::Result<std::uint32_t> read_varuint32(const std::uint8_t* data,
                                                         std::size_t size, std::size_t& offset);

// Prepends the 4-byte big-endian length. Rejects frames over kMaxFrameLen.
[[nodiscard]] base::Result<std::vector<std::uint8_t>> frame(std::vector<std::uint8_t> payload);
// Reads one length-prefixed frame from `buffer` starting at `offset`. Advances `offset` past it.
// Returns Unsupported(-ish `Parse`) when the buffer holds only part of a frame.
[[nodiscard]] base::Result<std::vector<std::uint8_t>> unframe(const std::uint8_t* buffer,
                                                             std::size_t size,
                                                             std::size_t& offset,
                                                             std::uint32_t max_length);

// --- client to core ---------------------------------------------------------------------------
struct ConnectTarget {
    // "raknet" with `value`, "realm" with an id, "friend" with an xuid.
    std::string kind;
    std::string value;
};

struct ConnectRequest {
    std::int32_t protocol = 2259;
    ConnectTarget target;
    bool client_cache = false;
    base::JsonValue client_data;
};

// KIND_CONNECT + the request as JSON, length-prefixed and ready to write.
[[nodiscard]] base::Result<std::vector<std::uint8_t>> encode_connect(const ConnectRequest& request);
// KIND_BATCH + varuint-length-prefixed packets. Rejects empty batches and empty packets.
[[nodiscard]] base::Result<std::vector<std::uint8_t>> encode_batch(
    const std::vector<std::vector<std::uint8_t>>& packets);

// --- core to client ---------------------------------------------------------------------------
enum class MessageKind : std::uint8_t { Handoff = 3, PackData = 4, Batch = 2, Transfer = 5, Disconnect = 6 };

struct SessionIdentity {
    std::string gamertag;
    std::string xuid;
    std::string uuid;
    std::string xuid_chain;  // "sandbox": "xuid": "gamertag"
};

struct PackArchive {
    std::string uuid;
    std::string version;
    std::uint64_t size = 0;
    std::string sha256;
};

struct Handoff {
    SessionIdentity identity;
    bool client_cache = false;
    bool packs_required = false;
    std::vector<PackArchive> packs;
    // Encoded startup packets (StartGame and friends) that precede the first batch.
    std::vector<std::vector<std::uint8_t>> startup;
};

struct PackChunk {
    std::uint32_t index = 0;
    std::vector<std::uint8_t> data;
};

struct Transfer {
    std::string host;
    std::uint16_t port = 0;
    std::uint64_t sequence = 0;
};

struct Disconnect {
    std::string reason;
    std::string message;
    std::uint64_t sequence = 0;
};

// One decoded core message.
struct CoreMessage {
    MessageKind kind = MessageKind::Batch;
    Handoff handoff;
    PackChunk pack;
    std::vector<std::vector<std::uint8_t>> batch;
    Transfer transfer;
    Disconnect disconnect;
};

[[nodiscard]] base::Result<CoreMessage> decode_core_message(const std::uint8_t* frame_data,
                                                            std::size_t size);

// Splits a batch body (everything after the kind byte) into packets.
[[nodiscard]] base::Result<std::vector<std::vector<std::uint8_t>>> split_batch(
    const std::uint8_t* body, std::size_t size);

// --- control channel --------------------------------------------------------------------------
// JSON-RPC 2.0 request/response over the same length framing, capped at kMaxControlFrameLen.
[[nodiscard]] base::Result<std::vector<std::uint8_t>> encode_control_request(std::uint32_t id,
                                                                            std::string_view method,
                                                                            base::JsonValue params);
[[nodiscard]] base::Result<base::JsonValue> decode_control_response(const std::uint8_t* frame_data,
                                                                   std::size_t size);

}  // namespace obsidian::net
