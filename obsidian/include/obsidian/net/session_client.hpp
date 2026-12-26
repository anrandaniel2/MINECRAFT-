// Session client: the socket the Go core serves.
//
// Socket discovery is part of the contract the core already implements: a `.addr` file or a socket
// under the configured directory, long paths replaced by a hashed `/tmp/cinnabar-<sha256>.sock`
// name. This client finds a socket the same way rather than inventing a second convention.
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "obsidian/base/result.hpp"
#include "obsidian/net/frame_codec.hpp"

namespace obsidian::net {

struct SessionEndpoint {
    std::string socket_path;
    bool hashed = false;
};

// Resolves the session socket for `socket_directory`, or the nearest running core's socket.
[[nodiscard]] base::Result<SessionEndpoint> discover_session_socket(
    const std::string& socket_directory);

class SessionClient {
public:
    SessionClient() = default;
    ~SessionClient();
    SessionClient(const SessionClient&) = delete;
    SessionClient& operator=(const SessionClient&) = delete;

    [[nodiscard]] base::Status connect(const std::string& socket_path);
    void disconnect();
    [[nodiscard]] bool connected() const noexcept { return handle_ >= 0; }

    // Queues a Connect frame (must be the first message on a fresh connection).
    [[nodiscard]] base::Status send_connect(const ConnectRequest& request);
    // Queues one Bedrock packet as a Batch frame.
    [[nodiscard]] base::Status send_packet(std::vector<std::uint8_t> packet);
    // Queues an already encoded batch.
    [[nodiscard]] base::Status send_batch(const std::vector<std::vector<std::uint8_t>>& packets);

    // Writes everything queued. Returns Timeout when the peer's buffer is full; the remainder stays
    // queued so a slow core never blocks a frame.
    [[nodiscard]] base::Status flush();
    // Reads whatever is available and appends decoded messages. Non-blocking.
    [[nodiscard]] base::Status poll(std::vector<CoreMessage>& out);
    // Blocks for `timeout_ms` for at least one message (used by the tools and tests).
    [[nodiscard]] base::Status wait_message(CoreMessage& out, int timeout_ms);

    [[nodiscard]] std::uint64_t bytes_sent() const noexcept { return bytes_sent_; }
    [[nodiscard]] std::uint64_t bytes_received() const noexcept { return bytes_received_; }
    [[nodiscard]] std::uint64_t frames_sent() const noexcept { return frames_sent_; }
    [[nodiscard]] std::uint64_t frames_received() const noexcept { return frames_received_; }

private:
    [[nodiscard]] base::Status queue_frame(std::vector<std::uint8_t> framed);

    int handle_ = -1;
    std::vector<std::uint8_t> out_buffer_;
    std::size_t out_offset_ = 0;
    std::vector<std::uint8_t> in_buffer_;
    std::uint64_t bytes_sent_ = 0;
    std::uint64_t bytes_received_ = 0;
    std::uint64_t frames_sent_ = 0;
    std::uint64_t frames_received_ = 0;
};

}  // namespace obsidian::net
