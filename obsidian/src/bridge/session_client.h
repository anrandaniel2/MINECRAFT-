// Client side of the Go core's local session stream (POSIX).
//
// Connects to the published session endpoint, checks that it is a socket owned by
// the current user, and exchanges length-prefixed frames. Socket and framing
// errors are reported as values; this class does not spawn or manage the core.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "bridge/frame_codec.h"
#include "support/result.h"

namespace obsidian::bridge {

enum class ConnectError {
    EmptySocketDirectory,
    EndpointMissing,     // No file at the endpoint path.
    NotASocket,          // The path exists but is not a Unix socket.
    NotReady,            // Socket mode is not the ready mode 0600; the core is still starting.
    WrongOwner,          // The socket belongs to another user.
    ConnectFailed,       // connect(2) failed; the owner is probably gone.
    Unsupported,         // Built for a platform without Unix sockets.
};

enum class IoError {
    Closed,              // Peer closed the stream.
    Timeout,             // No complete frame arrived before the deadline.
    System,              // Other read or write failure.
    Protocol,            // Malformed framing from the peer.
};

class SessionClient {
public:
    // Connects to the session endpoint in `socket_dir`. Non-blocking connect is not
    // needed here; the core accepts immediately once the socket is ready.
    [[nodiscard]] static support::Result<SessionClient, ConnectError> connect(
        const std::string& socket_dir);

    SessionClient(SessionClient&& other) noexcept;
    SessionClient& operator=(SessionClient&& other) noexcept;
    SessionClient(const SessionClient&) = delete;
    SessionClient& operator=(const SessionClient&) = delete;
    ~SessionClient();

    // Sends one frame. Blocks until the whole frame is written.
    [[nodiscard]] support::Result<std::monostate, IoError> send(std::span<const std::byte> payload);

    // Receives one frame, waiting at most `timeout_ms` milliseconds.
    // Pass a negative value to wait indefinitely.
    [[nodiscard]] support::Result<std::vector<std::byte>, IoError> receive(int timeout_ms);

    // Returns the descriptor for tests and diagnostics; -1 once moved from.
    [[nodiscard]] int native_handle() const noexcept { return fd_; }

private:
    explicit SessionClient(int fd) noexcept : fd_(fd) {}
    void close() noexcept;

    int fd_ = -1;
    FrameDecoder decoder_;
};

// Human-readable text for diagnostics; never includes the endpoint path.
[[nodiscard]] const char* describe(ConnectError error) noexcept;

}  // namespace obsidian::bridge
