// Frame codec tests. The expected bytes match crates/bridge/src/framed.rs.
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "bridge/frame_codec.h"

namespace {

using obsidian::bridge::encode_frame;
using obsidian::bridge::FrameDecoder;
using obsidian::bridge::FrameError;
using obsidian::bridge::FrameProtocolError;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++failures;
    }
}

std::vector<std::byte> bytes(std::initializer_list<unsigned> values) {
    std::vector<std::byte> out;
    for (unsigned v : values) {
        out.push_back(static_cast<std::byte>(v));
    }
    return out;
}

void encodes_big_endian_length_prefix() {
    const auto payload = bytes({0xAA, 0xBB, 0xCC});
    const auto frame = encode_frame(payload);
    check(frame == bytes({0, 0, 0, 3, 0xAA, 0xBB, 0xCC}), "length prefix is big-endian u32");
}

void decodes_whole_frame() {
    FrameDecoder decoder;
    decoder.feed(encode_frame(bytes({1, 2, 3})));
    const auto frame = decoder.next();
    check(frame.has_value() && *frame == bytes({1, 2, 3}), "decodes one complete frame");
    check(!decoder.next().has_value(), "no frame remains");
    check(decoder.buffered() == 0, "decoder drained");
}

void reassembles_split_input() {
    FrameDecoder decoder;
    const auto wire = encode_frame(bytes({9, 8, 7, 6}));
    // Feed one byte at a time, including mid-header splits.
    std::optional<std::vector<std::byte>> frame;
    for (std::size_t i = 0; i < wire.size(); ++i) {
        decoder.feed(std::span(wire).subspan(i, 1));
        frame = decoder.next();
        if (i + 1 < wire.size()) {
            check(!frame.has_value(), "no frame before the last byte");
        }
    }
    check(frame.has_value() && *frame == bytes({9, 8, 7, 6}), "reassembles byte-split frame");
}

void yields_back_to_back_frames() {
    FrameDecoder decoder;
    auto wire = encode_frame(bytes({1}));
    const auto second = encode_frame(bytes({2, 2}));
    wire.insert(wire.end(), second.begin(), second.end());
    decoder.feed(wire);
    const auto a = decoder.next();
    const auto b = decoder.next();
    check(a && *a == bytes({1}), "first of two frames");
    check(b && *b == bytes({2, 2}), "second of two frames");
}

void rejects_zero_length_header() {
    FrameDecoder decoder;
    decoder.feed(bytes({0, 0, 0, 0}));
    try {
        (void)decoder.next();
        check(false, "zero-length header is rejected");
    } catch (const FrameProtocolError& e) {
        check(e.kind() == FrameError::ZeroLength, "zero-length error kind");
    }
}

void rejects_oversize_before_buffering_payload() {
    FrameDecoder decoder(16);
    decoder.feed(bytes({0, 0, 0, 17}));  // Header only; payload never arrives.
    try {
        (void)decoder.next();
        check(false, "oversize header is rejected without the payload");
    } catch (const FrameProtocolError& e) {
        check(e.kind() == FrameError::TooLarge, "oversize error kind");
    }
}

void poisoned_decoder_refuses_further_use() {
    FrameDecoder decoder;
    decoder.feed(bytes({0, 0, 0, 0}));
    try {
        (void)decoder.next();
    } catch (const FrameProtocolError&) {
    }
    bool threw = false;
    try {
        (void)decoder.next();
    } catch (const std::logic_error&) {
        threw = true;
    }
    check(threw, "decoder is unusable after a protocol error");
}

void encode_enforces_maximum() {
    const std::vector<std::byte> payload(5, std::byte{0});
    bool threw = false;
    try {
        (void)encode_frame(payload, 4);
    } catch (const FrameProtocolError& e) {
        threw = e.kind() == FrameError::TooLarge;
    }
    check(threw, "encode rejects payload above maximum");
}

}  // namespace

int main() {
    encodes_big_endian_length_prefix();
    decodes_whole_frame();
    reassembles_split_input();
    yields_back_to_back_frames();
    rejects_zero_length_header();
    rejects_oversize_before_buffering_payload();
    poisoned_decoder_refuses_further_use();
    encode_enforces_maximum();
    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return EXIT_FAILURE;
    }
    std::puts("frame_codec_test: all checks passed");
    return EXIT_SUCCESS;
}
