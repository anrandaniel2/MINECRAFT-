#include "obsidian/net/session_client.hpp"

#include <cerrno>
#include <cstring>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "obsidian/base/log.hpp"
#include "obsidian/platform/filesystem.hpp"

namespace obsidian::net {
namespace {

constexpr int kReadChunk = 64 * 1024;
// Unix socket paths are limited to 108 bytes on Linux and 104 on BSD; anything longer is hashed.
constexpr std::size_t kMaxSocketPath = 100;

std::string hashed_socket_path(const std::string& path) {
    // FNV-1a is enough to make the name unique per path without pulling in a hash dependency; the
    // reference client uses sha256, and any stable digest satisfies the contract because the core
    // writes the file and the client reads it.
    std::uint64_t hash = 1469598103934665603ull;
    for (const char c : path) {
        hash ^= static_cast<std::uint8_t>(c);
        hash *= 1099511628211ull;
    }
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
    return std::string("/tmp/cinnabar-") + hex + ".sock";
}

}  // namespace

SessionClient::~SessionClient() { disconnect(); }

base::Result<SessionEndpoint> discover_session_socket(const std::string& socket_directory) {
    SessionEndpoint endpoint;
    const std::string direct = platform::join_path(socket_directory, "session.sock");
    if (platform::file_exists(direct) || platform::directory_exists(socket_directory) == false) {
        endpoint.socket_path = direct.size() <= kMaxSocketPath ? direct : hashed_socket_path(direct);
        endpoint.hashed = endpoint.socket_path != direct;
        return endpoint;
    }
    // The core may publish either a socket or an `.addr` file naming one.
    const std::string addr = platform::join_path(socket_directory, "session.addr");
    if (auto text = platform::read_text_file(addr); text) {
        std::string path = text.value();
        while (!path.empty() && (path.back() == '\n' || path.back() == '\r' || path.back() == ' ')) {
            path.pop_back();
        }
        if (!path.empty()) {
            endpoint.socket_path = path;
            endpoint.hashed = path.rfind("/tmp/cinnabar-", 0) == 0;
            return endpoint;
        }
    }
    if (platform::file_exists(direct)) {
        endpoint.socket_path = direct;
        return endpoint;
    }
    return base::Result<SessionEndpoint>{base::ErrorCode::NotFound,
                                         "no session socket in " + socket_directory};
}

base::Status SessionClient::connect(const std::string& socket_path) {
    disconnect();
    handle_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (handle_ < 0) {
        return base::Status{base::ErrorCode::IoFailure, "socket() failed"};
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (socket_path.size() >= sizeof(address.sun_path)) {
        disconnect();
        return base::Status{base::ErrorCode::InvalidArgument, "socket path too long"};
    }
    std::memcpy(address.sun_path, socket_path.data(), socket_path.size());
    if (::connect(handle_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        const std::string error = std::strerror(errno);
        disconnect();
        return base::Status{base::ErrorCode::Disconnected, "connect failed: " + error};
    }
    OBS_INFO("net", "session connected on %s", socket_path.c_str());
    return base::Status{};
}

void SessionClient::disconnect() {
    if (handle_ >= 0) {
        ::close(handle_);
        handle_ = -1;
    }
    out_buffer_.clear();
    out_offset_ = 0;
    in_buffer_.clear();
}

base::Status SessionClient::queue_frame(std::vector<std::uint8_t> framed) {
    if (!connected()) {
        return base::Status{base::ErrorCode::Disconnected, "session not connected"};
    }
    out_buffer_.insert(out_buffer_.end(), framed.begin(), framed.end());
    return base::Status{};
}

base::Status SessionClient::send_connect(const ConnectRequest& request) {
    auto encoded = encode_connect(request);
    if (!encoded) {
        return base::Status{encoded.error()};
    }
    return queue_frame(std::move(encoded.value()));
}

base::Status SessionClient::send_packet(std::vector<std::uint8_t> packet) {
    auto encoded = encode_batch({std::move(packet)});
    if (!encoded) {
        return base::Status{encoded.error()};
    }
    return queue_frame(std::move(encoded.value()));
}

base::Status SessionClient::send_batch(const std::vector<std::vector<std::uint8_t>>& packets) {
    auto encoded = encode_batch(packets);
    if (!encoded) {
        return base::Status{encoded.error()};
    }
    return queue_frame(std::move(encoded.value()));
}

base::Status SessionClient::flush() {
    if (!connected()) {
        return base::Status{base::ErrorCode::Disconnected, "session not connected"};
    }
    while (out_offset_ < out_buffer_.size()) {
        const ssize_t written =
            ::send(handle_, out_buffer_.data() + out_offset_, out_buffer_.size() - out_offset_,
                   MSG_NOSIGNAL);
        if (written < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return base::Status{base::ErrorCode::Timeout, "socket buffer full"};
            }
            return base::Status{base::ErrorCode::Disconnected, "send failed"};
        }
        out_offset_ += static_cast<std::size_t>(written);
        bytes_sent_ += static_cast<std::size_t>(written);
    }
    out_buffer_.clear();
    out_offset_ = 0;
    ++frames_sent_;
    return base::Status{};
}

base::Status SessionClient::poll(std::vector<CoreMessage>& out) {
    if (!connected()) {
        return base::Status{base::ErrorCode::Disconnected, "session not connected"};
    }
    std::vector<std::uint8_t> chunk(kReadChunk);
    for (;;) {
        const ssize_t received = ::recv(handle_, chunk.data(), chunk.size(), MSG_DONTWAIT);
        if (received == 0) {
            return base::Status{base::ErrorCode::Disconnected, "core closed the session"};
        }
        if (received < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            return base::Status{base::ErrorCode::Disconnected, "recv failed"};
        }
        in_buffer_.insert(in_buffer_.end(), chunk.begin(), chunk.begin() + received);
        bytes_received_ += static_cast<std::size_t>(received);
    }
    std::size_t offset = 0;
    for (;;) {
        auto payload = unframe(in_buffer_.data(), in_buffer_.size(), offset, kMaxFrameLen);
        if (!payload) {
            break;
        }
        auto decoded = decode_core_message(payload.value().data(), payload.value().size());
        if (!decoded) {
            return base::Status{decoded.error()};
        }
        out.push_back(std::move(decoded.value()));
        ++frames_received_;
    }
    if (offset > 0) {
        in_buffer_.erase(in_buffer_.begin(), in_buffer_.begin() + static_cast<std::ptrdiff_t>(offset));
    }
    return base::Status{};
}

base::Status SessionClient::wait_message(CoreMessage& out, int timeout_ms) {
    timeval timeout{};
    timeout.tv_sec = timeout_ms / 1000;
    timeout.tv_usec = (timeout_ms % 1000) * 1000;
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(handle_, &readable);
    const int ready = ::select(handle_ + 1, &readable, nullptr, nullptr, &timeout);
    if (ready <= 0) {
        return base::Status{base::ErrorCode::Timeout, "no message"};
    }
    std::vector<CoreMessage> messages;
    auto status = poll(messages);
    if (!status.ok()) {
        return status;
    }
    if (messages.empty()) {
        return base::Status{base::ErrorCode::Timeout, "no complete frame"};
    }
    out = std::move(messages.front());
    return base::Status{};
}

}  // namespace obsidian::net
