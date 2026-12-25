#include "bridge/session_client.h"

#include <utility>

#include "bridge/endpoint.h"

#if defined(__unix__) || defined(__APPLE__)
#define OBSIDIAN_POSIX_SOCKETS 1
#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace obsidian::bridge {

#if defined(OBSIDIAN_POSIX_SOCKETS)
namespace {

// Socket mode the core sets after listen(2); anything else means it is not ready.
constexpr mode_t kReadySocketMode = 0600;

// Socket buffer target. Large batches cross in one write, as the Rust side tunes it.
constexpr int kSocketBufferBytes = 4 * 1024 * 1024;

void tune(int fd) noexcept {
    // Best effort: the kernel may clamp the request, which is acceptable.
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &kSocketBufferBytes, sizeof kSocketBufferBytes);
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &kSocketBufferBytes, sizeof kSocketBufferBytes);
}

}  // namespace

support::Result<SessionClient, ConnectError> SessionClient::connect(const std::string& socket_dir) {
    if (socket_dir.empty()) {
        return support::fail(ConnectError::EmptySocketDirectory);
    }
    const std::string path = unix_endpoint_path(socket_dir, EndpointKind::Session);

    struct stat info{};
    if (lstat(path.c_str(), &info) != 0) {
        return support::fail(ConnectError::EndpointMissing);
    }
    if (!S_ISSOCK(info.st_mode)) {
        return support::fail(ConnectError::NotASocket);
    }
    if ((info.st_mode & 0777) != kReadySocketMode) {
        return support::fail(ConnectError::NotReady);
    }
    if (info.st_uid != geteuid()) {
        return support::fail(ConnectError::WrongOwner);
    }

    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return support::fail(ConnectError::ConnectFailed);
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof address.sun_path) {
        ::close(fd);
        return support::fail(ConnectError::ConnectFailed);
    }
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
        ::close(fd);
        return support::fail(ConnectError::ConnectFailed);
    }
    tune(fd);
    return SessionClient(fd);
}

SessionClient::SessionClient(SessionClient&& other) noexcept
    : fd_(std::exchange(other.fd_, -1)), decoder_(std::move(other.decoder_)) {}

SessionClient& SessionClient::operator=(SessionClient&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = std::exchange(other.fd_, -1);
        decoder_ = std::move(other.decoder_);
    }
    return *this;
}

SessionClient::~SessionClient() { close(); }

void SessionClient::close() noexcept {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

support::Result<std::monostate, IoError> SessionClient::send(std::span<const std::byte> payload) {
    if (fd_ < 0) {
        return support::fail(IoError::Closed);
    }
    std::vector<std::byte> wire;
    try {
        wire = encode_frame(payload);
    } catch (const FrameProtocolError&) {
        return support::fail(IoError::Protocol);
    }
    std::size_t sent = 0;
    while (sent < wire.size()) {
        const ssize_t n = ::send(fd_, wire.data() + sent, wire.size() - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return support::fail(errno == EPIPE ? IoError::Closed : IoError::System);
        }
        sent += static_cast<std::size_t>(n);
    }
    return std::monostate{};
}

support::Result<std::vector<std::byte>, IoError> SessionClient::receive(int timeout_ms) {
    if (fd_ < 0) {
        return support::fail(IoError::Closed);
    }
    while (true) {
        try {
            if (auto frame = decoder_.next()) {
                return std::move(*frame);
            }
        } catch (const FrameProtocolError&) {
            return support::fail(IoError::Protocol);
        }

        pollfd pfd{.fd = fd_, .events = POLLIN, .revents = 0};
        const int ready = ::poll(&pfd, 1, timeout_ms);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            return support::fail(IoError::System);
        }
        if (ready == 0) {
            return support::fail(IoError::Timeout);
        }

        std::byte chunk[64 * 1024];
        const ssize_t n = ::recv(fd_, chunk, sizeof chunk, 0);
        if (n == 0) {
            return support::fail(IoError::Closed);
        }
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            return support::fail(IoError::System);
        }
        decoder_.feed(std::span(chunk, static_cast<std::size_t>(n)));
    }
}

#else  // !OBSIDIAN_POSIX_SOCKETS

support::Result<SessionClient, ConnectError> SessionClient::connect(const std::string&) {
    return support::fail(ConnectError::Unsupported);
}

SessionClient::SessionClient(SessionClient&& other) noexcept
    : fd_(std::exchange(other.fd_, -1)), decoder_(std::move(other.decoder_)) {}

SessionClient& SessionClient::operator=(SessionClient&& other) noexcept {
    fd_ = std::exchange(other.fd_, -1);
    decoder_ = std::move(other.decoder_);
    return *this;
}

SessionClient::~SessionClient() = default;
void SessionClient::close() noexcept {}

support::Result<std::monostate, IoError> SessionClient::send(std::span<const std::byte>) {
    return support::fail(IoError::System);
}

support::Result<std::vector<std::byte>, IoError> SessionClient::receive(int) {
    return support::fail(IoError::System);
}

#endif

const char* describe(ConnectError error) noexcept {
    switch (error) {
        case ConnectError::EmptySocketDirectory:
            return "socket directory is empty";
        case ConnectError::EndpointMissing:
            return "core session endpoint is missing";
        case ConnectError::NotASocket:
            return "core session endpoint is not a Unix socket";
        case ConnectError::NotReady:
            return "core session endpoint is not ready";
        case ConnectError::WrongOwner:
            return "core session endpoint is owned by another user";
        case ConnectError::ConnectFailed:
            return "connecting to the core session endpoint failed";
        case ConnectError::Unsupported:
            return "this platform has no Unix socket support";
    }
    return "unknown connect error";
}

}  // namespace obsidian::bridge
