// Session client tests over a real Unix socket. The "core" is an in-process
// listener published the way the Go core publishes its endpoint: a socket at
// the derived path, mode 0600, owned by the current user.
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/types.h>
#include <unistd.h>

#include "bridge/endpoint.h"
#include "bridge/frame_codec.h"
#include "bridge/session_client.h"

namespace {

using obsidian::bridge::ConnectError;
using obsidian::bridge::encode_frame;
using obsidian::bridge::EndpointKind;
using obsidian::bridge::FrameDecoder;
using obsidian::bridge::IoError;
using obsidian::bridge::SessionClient;
using obsidian::bridge::unix_endpoint_path;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++failures;
    }
}

std::vector<std::byte> bytes(const std::string& text) {
    std::vector<std::byte> out;
    out.reserve(text.size());
    for (char c : text) {
        out.push_back(static_cast<std::byte>(c));
    }
    return out;
}

// A listening socket published at the session endpoint of `dir`.
class FakeCore {
public:
    explicit FakeCore(const std::string& dir, mode_t mode) {
        path_ = unix_endpoint_path(dir, EndpointKind::Session);
        listen_fd_ = socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, path_.c_str(), path_.size() + 1);
        unlink(path_.c_str());
        if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 ||
            listen(listen_fd_, 4) != 0) {
            std::fprintf(stderr, "FakeCore: bind/listen failed\n");
            ++failures;
            return;
        }
        chmod(path_.c_str(), mode);
    }
    ~FakeCore() {
        if (listen_fd_ >= 0) {
            ::close(listen_fd_);
        }
        unlink(path_.c_str());
    }
    FakeCore(const FakeCore&) = delete;
    FakeCore& operator=(const FakeCore&) = delete;

    int accept_one() const { return accept(listen_fd_, nullptr, nullptr); }

private:
    std::string path_;
    int listen_fd_ = -1;
};

// Writes raw bytes to a descriptor, for the core side of the exchange.
void write_all(int fd, const std::vector<std::byte>& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            return;
        }
        sent += static_cast<std::size_t>(n);
    }
}

// Reads exactly one frame from a descriptor, for the core side.
std::optional<std::vector<std::byte>> read_frame(int fd) {
    FrameDecoder decoder;
    std::byte chunk[256];
    while (true) {
        if (auto frame = decoder.next()) {
            return frame;
        }
        const ssize_t n = ::recv(fd, chunk, sizeof chunk, 0);
        if (n <= 0) {
            return std::nullopt;
        }
        decoder.feed(std::span(chunk, static_cast<std::size_t>(n)));
    }
}

std::string make_temp_dir() {
    char templ[] = "/tmp/obsidian-test-XXXXXX";
    char* dir = mkdtemp(templ);
    return dir ? std::string(dir) : std::string();
}

void round_trips_frames_with_core() {
    const std::string dir = make_temp_dir();
    check(!dir.empty(), "temp directory created");
    {
        FakeCore core(dir, 0600);
        auto client = SessionClient::connect(dir);
        check(client.has_value(), "connects to a ready endpoint");
        if (!client) {
            return;
        }
        const int peer = core.accept_one();

        check(client->send(bytes("hello core")).has_value(), "client sends a frame");
        auto received = read_frame(peer);
        check(received && *received == bytes("hello core"), "core receives the frame");

        write_all(peer, encode_frame(bytes("hello client")));
        auto reply = client->receive(2000);
        check(reply.has_value() && *reply == bytes("hello client"), "client receives a frame");

        // A second frame in the same write must come out as its own frame.
        auto both = encode_frame(bytes("one"));
        const auto two = encode_frame(bytes("two"));
        both.insert(both.end(), two.begin(), two.end());
        write_all(peer, both);
        auto first = client->receive(2000);
        auto second = client->receive(2000);
        check(first && *first == bytes("one"), "first of two back-to-back frames");
        check(second && *second == bytes("two"), "second of two back-to-back frames");

        // No data pending: the receive must time out instead of blocking.
        auto idle = client->receive(10);
        check(!idle.has_value() && idle.error() == IoError::Timeout, "idle receive times out");

        ::close(peer);
        auto closed = client->receive(2000);
        check(!closed.has_value() && closed.error() == IoError::Closed, "peer close is reported");
    }
    rmdir(dir.c_str());
}

void rejects_endpoint_that_is_not_ready() {
    const std::string dir = make_temp_dir();
    {
        FakeCore core(dir, 0755);  // Listening, but not published with mode 0600.
        auto client = SessionClient::connect(dir);
        check(!client.has_value() && client.error() == ConnectError::NotReady,
              "endpoint without mode 0600 is not ready");
    }
    rmdir(dir.c_str());
}

void reports_missing_endpoint() {
    const std::string dir = make_temp_dir();
    auto client = SessionClient::connect(dir);
    check(!client.has_value() && client.error() == ConnectError::EndpointMissing,
          "missing endpoint is reported");
    rmdir(dir.c_str());
}

void rejects_empty_directory() {
    auto client = SessionClient::connect("");
    check(!client.has_value() && client.error() == ConnectError::EmptySocketDirectory,
          "empty socket directory is rejected");
}

void rejects_regular_file_at_endpoint() {
    const std::string dir = make_temp_dir();
    const std::string path = unix_endpoint_path(dir, EndpointKind::Session);
    const int fd = open(path.c_str(), O_CREAT | O_WRONLY, 0600);
    if (fd >= 0) {
        ::close(fd);
    }
    auto client = SessionClient::connect(dir);
    check(!client.has_value() && client.error() == ConnectError::NotASocket,
          "regular file at endpoint is not a socket");
    unlink(path.c_str());
    rmdir(dir.c_str());
}

}  // namespace

int main() {
    round_trips_frames_with_core();
    rejects_endpoint_that_is_not_ready();
    reports_missing_endpoint();
    rejects_empty_directory();
    rejects_regular_file_at_endpoint();
    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return EXIT_FAILURE;
    }
    std::puts("session_client_test: all checks passed");
    return EXIT_SUCCESS;
}
