#include "obsidian/net/frame_codec.hpp"

#include <cstring>

namespace obsidian::net {
namespace {

std::vector<std::uint8_t> to_bytes(std::string_view text) {
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

std::string to_string(const std::uint8_t* data, std::size_t size) {
    return std::string(reinterpret_cast<const char*>(data), size);
}

base::Result<std::vector<std::uint8_t>> json_payload(const base::JsonValue& value) {
    const std::string text = value.dump(0);
    return to_bytes(text);
}

}  // namespace

void put_varuint32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    while (value >= 0x80u) {
        out.push_back(static_cast<std::uint8_t>((value & 0x7fu) | 0x80u));
        value >>= 7u;
    }
    out.push_back(static_cast<std::uint8_t>(value));
}

base::Result<std::uint32_t> read_varuint32(const std::uint8_t* data, std::size_t size,
                                           std::size_t& offset) {
    std::uint32_t value = 0;
    int shift = 0;
    while (offset < size) {
        const std::uint8_t byte = data[offset++];
        value |= static_cast<std::uint32_t>(byte & 0x7fu) << shift;
        if ((byte & 0x80u) == 0u) {
            return value;
        }
        shift += 7;
        if (shift > 28) {
            break;
        }
    }
    return base::Result<std::uint32_t>{base::ErrorCode::ProtocolViolation, "truncated varuint"};
}

base::Result<std::vector<std::uint8_t>> frame(std::vector<std::uint8_t> payload) {
    if (payload.size() > kMaxFrameLen) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::ProtocolViolation,
                                                       "frame exceeds 64 MiB"};
    }
    const auto length = static_cast<std::uint32_t>(payload.size());
    std::vector<std::uint8_t> out;
    out.reserve(payload.size() + 4);
    out.push_back(static_cast<std::uint8_t>((length >> 24u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((length >> 16u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((length >> 8u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(length & 0xffu));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

base::Result<std::vector<std::uint8_t>> unframe(const std::uint8_t* buffer, std::size_t size,
                                               std::size_t& offset, std::uint32_t max_length) {
    if (offset + 4 > size) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Timeout,
                                                       "need more bytes for the length prefix"};
    }
    const std::uint32_t length = (static_cast<std::uint32_t>(buffer[offset]) << 24u) |
                                 (static_cast<std::uint32_t>(buffer[offset + 1]) << 16u) |
                                 (static_cast<std::uint32_t>(buffer[offset + 2]) << 8u) |
                                 static_cast<std::uint32_t>(buffer[offset + 3]);
    if (length > max_length) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::ProtocolViolation,
                                                       "frame length over the limit"};
    }
    if (offset + 4 + length > size) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::Timeout,
                                                       "frame body not fully received"};
    }
    std::vector<std::uint8_t> payload(buffer + offset + 4, buffer + offset + 4 + length);
    offset += 4 + length;
    return payload;
}

base::Result<std::vector<std::uint8_t>> encode_connect(const ConnectRequest& request) {
    base::JsonValue root = base::JsonValue::object();
    root["protocol"] = base::JsonValue(request.protocol);
    if (!request.target.kind.empty()) {
        base::JsonValue target = base::JsonValue::object();
        target["kind"] = base::JsonValue(request.target.kind);
        target["value"] = base::JsonValue(request.target.value);
        root["target"] = std::move(target);
    }
    root["client_cache"] = base::JsonValue(request.client_cache);
    root["client_data"] = request.client_data;
    auto payload = json_payload(root);
    if (!payload) {
        return payload;
    }
    std::vector<std::uint8_t> body;
    body.reserve(payload.value().size() + 1);
    body.push_back(kKindConnect);
    body.insert(body.end(), payload.value().begin(), payload.value().end());
    return frame(std::move(body));
}

base::Result<std::vector<std::uint8_t>> encode_batch(
    const std::vector<std::vector<std::uint8_t>>& packets) {
    if (packets.empty()) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::InvalidArgument,
                                                       "empty batch"};
    }
    std::vector<std::uint8_t> body;
    body.push_back(kKindBatch);
    for (const std::vector<std::uint8_t>& packet : packets) {
        if (packet.empty()) {
            return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::InvalidArgument,
                                                           "empty packet in batch"};
        }
        put_varuint32(body, static_cast<std::uint32_t>(packet.size()));
        body.insert(body.end(), packet.begin(), packet.end());
    }
    return frame(std::move(body));
}

base::Result<std::vector<std::vector<std::uint8_t>>> split_batch(const std::uint8_t* body,
                                                                std::size_t size) {
    std::vector<std::vector<std::uint8_t>> packets;
    std::size_t offset = 0;
    while (offset < size) {
        auto length = read_varuint32(body, size, offset);
        if (!length) {
            return base::Result<std::vector<std::vector<std::uint8_t>>>{length.error()};
        }
        const std::size_t packet_length = length.value();
        if (packet_length == 0 || offset + packet_length > size) {
            return base::Result<std::vector<std::vector<std::uint8_t>>>{
                base::ErrorCode::ProtocolViolation, "batch packet length out of range"};
        }
        packets.emplace_back(body + offset, body + offset + packet_length);
        offset += packet_length;
    }
    return packets;
}

base::Result<CoreMessage> decode_core_message(const std::uint8_t* frame_data, std::size_t size) {
    if (size == 0) {
        return base::Result<CoreMessage>{base::ErrorCode::ProtocolViolation, "empty frame"};
    }
    CoreMessage message;
    const std::uint8_t kind = frame_data[0];
    const std::uint8_t* body = frame_data + 1;
    const std::size_t body_size = size - 1;
    switch (kind) {
        case kKindBatch: {
            auto packets = split_batch(body, body_size);
            if (!packets) {
                return base::Result<CoreMessage>{packets.error()};
            }
            message.kind = MessageKind::Batch;
            message.batch = std::move(packets.value());
            return message;
        }
        case kKindPackData: {
            if (body_size < 5) {
                return base::Result<CoreMessage>{base::ErrorCode::ProtocolViolation,
                                                 "truncated pack data"};
            }
            message.kind = MessageKind::PackData;
            message.pack.index = (static_cast<std::uint32_t>(body[0]) << 24u) |
                                 (static_cast<std::uint32_t>(body[1]) << 16u) |
                                 (static_cast<std::uint32_t>(body[2]) << 8u) |
                                 static_cast<std::uint32_t>(body[3]);
            message.pack.data.assign(body + 4, body + body_size);
            return message;
        }
        case kKindHandoff: {
            if (body_size < 4) {
                return base::Result<CoreMessage>{base::ErrorCode::ProtocolViolation,
                                                 "truncated handoff"};
            }
            const std::uint32_t metadata_length = (static_cast<std::uint32_t>(body[0]) << 24u) |
                                                  (static_cast<std::uint32_t>(body[1]) << 16u) |
                                                  (static_cast<std::uint32_t>(body[2]) << 8u) |
                                                  static_cast<std::uint32_t>(body[3]);
            if (4 + metadata_length > body_size) {
                return base::Result<CoreMessage>{base::ErrorCode::ProtocolViolation,
                                                 "handoff metadata overruns frame"};
            }
            auto parsed = base::parse_json(to_string(body + 4, metadata_length));
            if (!parsed) {
                return base::Result<CoreMessage>{base::ErrorCode::ProtocolViolation,
                                                 "handoff metadata is not JSON"};
            }
            message.kind = MessageKind::Handoff;
            const base::JsonValue& root = parsed.value();
            message.handoff.client_cache = root.bool_or("client_cache", false);
            message.handoff.packs_required = root.bool_or("packs_required", false);
            if (const base::JsonValue* identity = root.find("identity"); identity != nullptr) {
                message.handoff.identity.gamertag = identity->string_or("gamertag", "");
                message.handoff.identity.xuid = identity->string_or("xuid", "");
                message.handoff.identity.uuid = identity->string_or("uuid", "");
            }
            if (const base::JsonValue* packs = root.find("packs"); packs != nullptr) {
                for (std::size_t index = 0; index < packs->size(); ++index) {
                    const base::JsonValue& entry = (*packs)[index];
                    PackArchive archive;
                    archive.uuid = entry.string_or("uuid", "");
                    archive.version = entry.string_or("version", "");
                    archive.size = static_cast<std::uint64_t>(entry.number_or("size", 0.0f));
                    archive.sha256 = entry.string_or("sha256", "");
                    message.handoff.packs.push_back(std::move(archive));
                }
            }
            const std::uint8_t* startup = body + 4 + metadata_length;
            const std::size_t startup_size = body_size - 4 - metadata_length;
            if (startup_size > 0) {
                auto packets = split_batch(startup, startup_size);
                if (!packets) {
                    return base::Result<CoreMessage>{packets.error()};
                }
                message.handoff.startup = std::move(packets.value());
            }
            return message;
        }
        case kKindTransfer: {
            auto parsed = base::parse_json(to_string(body, body_size));
            if (!parsed) {
                return base::Result<CoreMessage>{base::ErrorCode::ProtocolViolation,
                                                 "transfer is not JSON"};
            }
            message.kind = MessageKind::Transfer;
            message.transfer.host = parsed.value().string_or("host", "");
            message.transfer.port = static_cast<std::uint16_t>(parsed.value().number_or("port", 0.0f));
            message.transfer.sequence =
                static_cast<std::uint64_t>(parsed.value().number_or("sequence", 0.0f));
            return message;
        }
        case kKindDisconnect: {
            auto parsed = base::parse_json(to_string(body, body_size));
            if (!parsed) {
                return base::Result<CoreMessage>{base::ErrorCode::ProtocolViolation,
                                                 "disconnect is not JSON"};
            }
            message.kind = MessageKind::Disconnect;
            message.disconnect.reason = parsed.value().string_or("reason", "");
            message.disconnect.message = parsed.value().string_or("message", "");
            message.disconnect.sequence =
                static_cast<std::uint64_t>(parsed.value().number_or("sequence", 0.0f));
            return message;
        }
        default:
            return base::Result<CoreMessage>{base::ErrorCode::ProtocolViolation, "unknown frame kind"};
    }
}

base::Result<std::vector<std::uint8_t>> encode_control_request(std::uint32_t id,
                                                             std::string_view method,
                                                             base::JsonValue params) {
    base::JsonValue root = base::JsonValue::object();
    root["jsonrpc"] = base::JsonValue("2.0");
    root["id"] = base::JsonValue(static_cast<int>(id));
    root["method"] = base::JsonValue(std::string(method));
    root["params"] = std::move(params);
    auto payload = json_payload(root);
    if (!payload) {
        return payload;
    }
    if (payload.value().size() > kMaxControlFrameLen) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::InvalidArgument,
                                                       "control request too large"};
    }
    return frame(std::move(payload.value()));
}

base::Result<base::JsonValue> decode_control_response(const std::uint8_t* frame_data,
                                                     std::size_t size) {
    if (size == 0 || size > kMaxControlFrameLen) {
        return base::Result<base::JsonValue>{base::ErrorCode::ProtocolViolation,
                                            "control frame size out of range"};
    }
    return base::parse_json(to_string(frame_data, size));
}

}  // namespace obsidian::net
