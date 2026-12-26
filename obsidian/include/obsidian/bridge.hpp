// Local bridge to the preserved Go core.
//
// Wire contract (crates/bridge/data/contract.json, generated Go/Rust):
//   frame      = uint32 big-endian payload length + payload
//   session    = max 64 MiB frames; control = max 64 KiB frames
//   kinds      = 1 Connect, 2 Batch, 3 Handoff, 4 PackData, 5 Transfer, 6 Disconnect
//   Connect    = kind + JSON (sessionConnectRequest)
//   Batch      = kind + varuint32-length-prefixed encoded Bedrock packets
//   Handoff    = kind + uint32 BE metadata length + JSON + varuint32-length-prefixed
//                startup packets ending with StartGame
//   PackData   = kind + uint32 BE pack index + archive bytes
//   Transfer   = kind + JSON sessionTransfer   (terminal)
//   Disconnect = kind + JSON sessionDisconnect (terminal)
//
// Endpoints: Unix domain sockets named control.sock / session.sock inside a
// per-user socket directory (long paths fall back to a SHA-256 name);
// on Windows the Go core publishes "127.0.0.1:port\n" in control.addr /
// session.addr files and the client connects over loopback TCP.
#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace obsidian::bridge {

inline constexpr uint32_t kMaxFrameLen = 67'108'864;
inline constexpr uint32_t kMaxControlFrameLen = 65'536;
inline constexpr size_t kQueuedFrames = 16;
inline constexpr uint8_t kKindConnect = 1;
inline constexpr uint8_t kKindBatch = 2;
inline constexpr uint8_t kKindHandoff = 3;
inline constexpr uint8_t kKindPackData = 4;
inline constexpr uint8_t kKindTransfer = 5;
inline constexpr uint8_t kKindDisconnect = 6;
inline constexpr const char* kControlUnixName = "control.sock";
inline constexpr const char* kSessionUnixName = "session.sock";
inline constexpr const char* kControlWindowsName = "control.addr";
inline constexpr const char* kSessionWindowsName = "session.addr";

// Resolves the on-disk endpoint path for a socket directory, applying the
// same 103-byte limit and SHA-256 fallback naming as the Go core.
[[nodiscard]] std::string unixEndpointPath(std::string_view socketDir, std::string_view endpointName);

// Validates a Windows-published "127.0.0.1:<port>\n" publication body.
[[nodiscard]] std::optional<uint16_t> parseWindowsPublication(std::string_view body);

// One framed bidirectional stream. readFrame returns std::nullopt on clean
// EOF between frames; malformed/oversized frames surface as an error state.
class FramedStream {
public:
    virtual ~FramedStream() = default;
    FramedStream(const FramedStream&) = delete;
    FramedStream& operator=(const FramedStream&) = delete;
    FramedStream() = default;

    // Reads exactly one frame. Returns false and sets eof()/error() on failure.
    bool readFrame(std::vector<uint8_t>& out, uint32_t maxLen);
    bool writeFrame(std::span<const uint8_t> payload);
    virtual void close() = 0;
    [[nodiscard]] virtual bool isOpen() const = 0;
    // Optional per-stream I/O timeouts (POSIX fd streams); default no-op.
    virtual void setTimeoutMillis(int /*receiveMillis*/, int /*sendMillis*/) {}
    [[nodiscard]] bool eof() const { return eof_; }
    [[nodiscard]] const std::string& error() const { return error_; }

protected:
    virtual bool readExact(std::span<uint8_t> dst) = 0;
    virtual bool writeExact(std::span<const uint8_t> src) = 0;
    bool fail(std::string message) { error_ = std::move(message); return false; }
    bool closedEof() { eof_ = true; return false; }

private:
    bool eof_ = false;
    std::string error_;
};

// RAII stream over a POSIX socket fd (Unix domain or TCP). Takes ownership.
class FdStream final : public FramedStream {
public:
    explicit FdStream(int fd) : fd_(fd) {}
    ~FdStream() override { close(); }
    FdStream(const FdStream&) = delete;
    FdStream& operator=(const FdStream&) = delete;
    void close() override;
    [[nodiscard]] bool isOpen() const override { return fd_ >= 0; }
    [[nodiscard]] int fd() const { return fd_; }
    void setTimeoutMillis(int receiveMillis, int sendMillis) override;

protected:
    bool readExact(std::span<uint8_t> dst) override;
    bool writeExact(std::span<const uint8_t> src) override;

private:
    int fd_ = -1;
};

// Connects to a framed endpoint in socketDir. On Unix this connects the
// named socket; on Windows it reads the published loopback address first.
[[nodiscard]] std::unique_ptr<FdStream> connectEndpoint(std::string_view socketDir, std::string_view unixName,
                                                        std::string_view windowsName, std::string& error);

// Control channel: one JSON-RPC request per connection, 2 s I/O phases
// matching the Go control server.
class ControlClient {
public:
    ControlClient() = default;
    explicit ControlClient(std::string socketDir) : socketDir_(std::move(socketDir)) {}
    void setSocketDir(std::string dir) { socketDir_ = std::move(dir); }
    // Sends one framed JSON request; returns the framed JSON response body.
    [[nodiscard]] std::optional<std::string> call(std::string_view requestJson, std::string& error) const;

private:
    std::string socketDir_;
};

// ---- Session messages -------------------------------------------------------

struct HandoffMessage {
    std::string metadataJson;
    std::vector<std::vector<uint8_t>> startupPackets; // each a full encoded packet
};
struct BatchMessage {
    std::vector<std::vector<uint8_t>> packets;
};
struct PackDataMessage {
    uint32_t index = 0;
    std::vector<uint8_t> bytes;
};
struct TransferMessage {
    std::string json; // sessionTransfer
};
struct DisconnectMessage {
    std::string json; // sessionDisconnect
};
using SessionMessage = std::variant<HandoffMessage, BatchMessage, PackDataMessage, TransferMessage, DisconnectMessage>;

// Parses one session frame payload (kind byte + body). Returns nullopt and
// sets error for malformed frames (mirroring Go's errMalformedSession bounds).
[[nodiscard]] std::optional<SessionMessage> parseSessionFrame(std::span<const uint8_t> payload, std::string& error);

// Builders (client -> core direction uses the identical layout).
[[nodiscard]] std::vector<uint8_t> buildConnectFrame(std::string_view requestJson);
[[nodiscard]] std::vector<uint8_t> buildBatchFrame(std::span<const std::vector<uint8_t>> packets);
[[nodiscard]] std::string buildTransferFollowConnect(std::string_view requestJson); // alias kept explicit

// Bounded FIFO between the session reader thread and the game thread,
// matching the Rust client's 16-frame queue behaviour.
class FrameQueue {
public:
    explicit FrameQueue(size_t capacity = kQueuedFrames) : capacity_(capacity) {}
    bool push(std::vector<uint8_t> frame); // false when full or closed
    std::optional<std::vector<uint8_t>> pop();
    bool tryPop(std::vector<uint8_t>& out);
    void close();
    [[nodiscard]] size_t size() const;
    [[nodiscard]] bool closed() const;

private:
    mutable std::mutex mutex_;
    std::deque<std::vector<uint8_t>> queue_;
    size_t capacity_;
    bool closed_ = false;
};

} // namespace obsidian::bridge
