#include "obsidian/bridge.hpp"

#include "obsidian/core.hpp"
#include "obsidian/wire.hpp"

#include <algorithm>
#include <cstring>

// POSIX sockets are used on Linux, macOS and Android. Windows uses the
// published loopback TCP address with Winsock; both paths share framing.
#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <arpa/inet.h>
#  include <cerrno>
#  include <sys/socket.h>
#  include <sys/stat.h>
#  include <sys/un.h>
#  include <unistd.h>
#endif

#include <cstdio>
#include <fstream>
#include <sstream>

namespace obsidian::bridge {
namespace {

#if !defined(_WIN32)
// Mirrors Go's unixEndpointPathNamed: join + Clean, direct when <= 103 bytes,
// otherwise <fallbackDir>/cinnabar-<sha256[:16] hex>.sock.
std::string cleanPath(std::string joined) {
    // Lexical clean: collapse "//", "." and ".." textually (filepath.Clean).
    bool absolute = !joined.empty() && joined.front() == '/';
    std::vector<std::string> parts;
    std::string cur;
    auto flush = [&]() {
        if (cur.empty() || cur == ".") { cur.clear(); return; }
        if (cur == "..") {
            if (!parts.empty() && parts.back() != "..") parts.pop_back();
            else if (!absolute) parts.emplace_back("..");
        } else {
            parts.push_back(cur);
        }
        cur.clear();
    };
    for (char c : joined) {
        if (c == '/') flush();
        else cur += c;
    }
    flush();
    std::string out = absolute ? "/" : "";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i != 0) out += '/';
        out += parts[i];
    }
    if (out.empty()) out = ".";
    return out;
}

std::string fallbackDir() {
#if defined(__ANDROID__)
    return "/data/local/tmp";
#elif defined(__APPLE__)
    auto* tmp = std::getenv("TMPDIR");
    return tmp != nullptr && *tmp != '\0' ? tmp : "/tmp";
#else
    auto* xruntime = std::getenv("XDG_RUNTIME_DIR");
    if (xruntime != nullptr && *xruntime != '\0') return xruntime;
    auto* tmp = std::getenv("TMPDIR");
    return tmp != nullptr && *tmp != '\0' ? tmp : "/tmp";
#endif
}
#endif

bool readU32Be(std::span<const uint8_t> data, size_t& pos, uint32_t& out) {
    if (data.size() - pos < 4) return false;
    out = (uint32_t(data[pos]) << 24) | (uint32_t(data[pos + 1]) << 16) |
          (uint32_t(data[pos + 2]) << 8) | uint32_t(data[pos + 3]);
    pos += 4;
    return true;
}

std::vector<std::vector<uint8_t>> splitVarPackets(std::span<const uint8_t> body, bool& ok) {
    std::vector<std::vector<uint8_t>> packets;
    ok = true;
    while (!body.empty()) {
        auto len = wire::readVarU32(body);
        if (!len) { ok = false; return packets; }
        body = body.subspan(len->second);
        if (len->first == 0 || len->first > body.size() || len->first > kMaxFrameLen) {
            ok = false;
            return packets;
        }
        packets.emplace_back(body.begin(), body.begin() + len->first);
        body = body.subspan(len->first);
    }
    if (packets.empty()) ok = false;
    return packets;
}

} // namespace

std::string unixEndpointPath(std::string_view socketDir, std::string_view endpointName) {
#if defined(_WIN32)
    (void)socketDir;
    (void)endpointName;
    return {};
#else
    std::string joined(socketDir);
    if (!joined.empty() && joined.back() != '/') joined += '/';
    joined.append(endpointName);
    std::string direct = cleanPath(joined);
    constexpr size_t kMaxPathBytes = 103; // conservative across Linux/macOS
    if (direct.size() <= kMaxPathBytes) return direct;
    auto digest = sha256(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(direct.data()), direct.size()));
    std::string hex = toHex(std::span<const uint8_t>(digest.data(), 16));
    return fallbackDir() + "/cinnabar-" + hex + ".sock";
#endif
}

std::optional<uint16_t> parseWindowsPublication(std::string_view body) {
    if (body.size() < 2 || body.size() > 128 || body.back() != '\n') return std::nullopt;
    std::string_view address = body.substr(0, body.size() - 1);
    if (address != address.substr(address.find_first_not_of(" ") == std::string_view::npos ? 0 : 0)) {}
    for (char c : address) {
        if (uint8_t(c) > 0x7F || c == ' ' || c == '\t' || c == '\r' || c == '\n') return std::nullopt;
    }
    constexpr std::string_view prefix = "127.0.0.1:";
    if (!address.starts_with(prefix)) return std::nullopt;
    std::string_view portText = address.substr(prefix.size());
    if (portText.empty() || portText.size() > 5) return std::nullopt;
    if (portText.size() > 1 && portText.front() == '0') return std::nullopt;
    uint32_t port = 0;
    for (char c : portText) {
        if (c < '0' || c > '9') return std::nullopt;
        port = port * 10 + uint32_t(c - '0');
    }
    if (port == 0 || port > 65535) return std::nullopt;
    return uint16_t(port);
}

// ---- FramedStream -----------------------------------------------------------

bool FramedStream::readFrame(std::vector<uint8_t>& out, uint32_t maxLen) {
    uint8_t header[4];
    // Clean EOF only between frames: peek by attempting the header read; a
    // zero-byte first read means the peer closed between frames.
    size_t got = 0;
    while (got < 4) {
        std::span<uint8_t> dst(header + got, 4 - got);
        size_t before = got;
        if (!readExact(dst)) {
            if (got == 0) { closedEof(); return false; }
            (void)before;
            return fail("streamnet: read frame header");
        }
        got = 4;
    }
    uint32_t length = (uint32_t(header[0]) << 24) | (uint32_t(header[1]) << 16) |
                      (uint32_t(header[2]) << 8) | uint32_t(header[3]);
    if (length == 0) return fail("streamnet: frame length must be positive");
    if (length > maxLen) return fail("streamnet: frame exceeds limit");
    out.assign(length, 0);
    if (!readExact(out)) return fail("streamnet: read frame payload");
    return true;
}

bool FramedStream::writeFrame(std::span<const uint8_t> payload) {
    if (payload.empty() || payload.size() > kMaxFrameLen) return fail("streamnet: invalid frame length");
    uint8_t header[4] = {uint8_t(payload.size() >> 24), uint8_t(payload.size() >> 16),
                         uint8_t(payload.size() >> 8), uint8_t(payload.size())};
    if (!writeExact(header)) return fail("streamnet: write frame header");
    if (!writeExact(payload)) return fail("streamnet: write frame payload");
    return true;
}

// ---- FdStream ---------------------------------------------------------------

void FdStream::close() {
    if (fd_ >= 0) {
#if defined(_WIN32)
        closesocket(SOCKET(fd_));
#else
        ::close(fd_);
#endif
        fd_ = -1;
    }
}

void FdStream::setTimeoutMillis(int receiveMillis, int sendMillis) {
#if defined(_WIN32)
    DWORD rcv = DWORD(receiveMillis);
    DWORD snd = DWORD(sendMillis);
    setsockopt(SOCKET(fd_), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcv), sizeof(rcv));
    setsockopt(SOCKET(fd_), SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&snd), sizeof(snd));
#else
    if (fd_ < 0) return;
    auto toTimeval = [](int ms) {
        timeval tv{};
        tv.tv_sec = ms / 1000;
        tv.tv_usec = (ms % 1000) * 1000;
        return tv;
    };
    timeval rcv = toTimeval(receiveMillis);
    timeval snd = toTimeval(sendMillis);
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &rcv, sizeof(rcv));
    ::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &snd, sizeof(snd));
#endif
}

bool FdStream::readExact(std::span<uint8_t> dst) {
    size_t done = 0;
    while (done < dst.size()) {
#if defined(_WIN32)
        int n = ::recv(SOCKET(fd_), reinterpret_cast<char*>(dst.data() + done),
                       int(dst.size() - done), 0);
        if (n <= 0) return false;
#else
        ssize_t n = ::recv(fd_, dst.data() + done, dst.size() - done, 0);
        if (n <= 0) return false;
#endif
        done += size_t(n);
    }
    return true;
}

bool FdStream::writeExact(std::span<const uint8_t> src) {
    size_t done = 0;
    while (done < src.size()) {
#if defined(_WIN32)
        int n = ::send(SOCKET(fd_), reinterpret_cast<const char*>(src.data() + done),
                       int(src.size() - done), 0);
        if (n <= 0) return false;
#else
        ssize_t n = ::send(fd_, src.data() + done, src.size() - done, MSG_NOSIGNAL);
        if (n <= 0) return false;
#endif
        done += size_t(n);
    }
    return true;
}

std::unique_ptr<FdStream> connectEndpoint(std::string_view socketDir, std::string_view unixName,
                                          std::string_view windowsName, std::string& error) {
#if defined(_WIN32)
    (void)unixName;
    static std::once_flag winsockOnce;
    std::call_once(winsockOnce, [] {
        WSADATA wsa{};
        (void)WSAStartup(MAKEWORD(2, 2), &wsa);
    });
    std::string path(socketDir);
    if (!path.empty() && path.back() != '\\') path += '\\';
    path.append(windowsName);
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0 || (st.st_mode & S_IFMT) != S_IFREG) {
        // stat follows links; strict symlink refusal mirrors the Go core.
        error = "streamnet: endpoint publication is not a regular file";
        return nullptr;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "streamnet: cannot read endpoint publication"; return nullptr; }
    std::ostringstream body;
    body << in.rdbuf();
    auto port = parseWindowsPublication(body.str());
    if (!port) { error = "streamnet: invalid endpoint publication"; return nullptr; }
    SOCKET sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) { error = "streamnet: socket() failed"; return nullptr; }
    BOOL noDelay = TRUE;
    ::setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(*port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(sock);
        error = "streamnet: cannot connect to published endpoint";
        return nullptr;
    }
    return std::make_unique<FdStream>(int(sock));
#else
    (void)windowsName;
    std::string path = unixEndpointPath(socketDir, unixName);
    if (path.size() >= sizeof(sockaddr_un::sun_path)) {
        error = "streamnet: Unix endpoint path too long";
        return nullptr;
    }
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0 || !S_ISSOCK(st.st_mode)) {
        error = "streamnet: endpoint is not a Unix socket: " + path;
        return nullptr;
    }
    if (st.st_uid != ::geteuid()) {
        error = "streamnet: Unix endpoint is not owned by the current user";
        return nullptr;
    }
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { error = "streamnet: socket() failed"; return nullptr; }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        error = "streamnet: cannot connect to Unix endpoint: " + path;
        return nullptr;
    }
    return std::make_unique<FdStream>(fd);
#endif
}

// ---- ControlClient ----------------------------------------------------------

std::optional<std::string> ControlClient::call(std::string_view requestJson, std::string& error) const {
    if (requestJson.size() > kMaxControlFrameLen) {
        error = "control: request exceeds 64 KiB";
        return std::nullopt;
    }
    auto stream = connectEndpoint(socketDir_, kControlUnixName, kControlWindowsName, error);
    if (!stream) return std::nullopt;
    stream->setTimeoutMillis(2000, 2000); // Go server bounds each phase at 2 s
    if (!stream->writeFrame(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(requestJson.data()),
                                                     requestJson.size()))) {
        error = stream->error();
        return std::nullopt;
    }
    std::vector<uint8_t> response;
    if (!stream->readFrame(response, kMaxControlFrameLen)) {
        error = stream->error().empty() ? "control: no response" : stream->error();
        return std::nullopt;
    }
    return std::string(response.begin(), response.end());
}

// ---- Session frames ---------------------------------------------------------

std::optional<SessionMessage> parseSessionFrame(std::span<const uint8_t> payload, std::string& error) {
    if (payload.empty()) { error = "proxy: malformed session message: empty frame"; return std::nullopt; }
    uint8_t kind = payload[0];
    std::span<const uint8_t> body = payload.subspan(1);
    switch (kind) {
        case kKindBatch: {
            bool ok = false;
            auto packets = splitVarPackets(body, ok);
            if (!ok) { error = "proxy: malformed session message: batch packet length"; return std::nullopt; }
            return BatchMessage{std::move(packets)};
        }
        case kKindHandoff: {
            size_t pos = 0;
            uint32_t metaLen = 0;
            if (!readU32Be(body, pos, metaLen) || metaLen > body.size() - pos) {
                error = "proxy: malformed session message: handoff metadata";
                return std::nullopt;
            }
            HandoffMessage handoff;
            handoff.metadataJson.assign(reinterpret_cast<const char*>(body.data() + pos), metaLen);
            pos += metaLen;
            bool ok = false;
            handoff.startupPackets = splitVarPackets(body.subspan(pos), ok);
            if (!ok && pos < body.size()) {
                error = "proxy: malformed session message: handoff packets";
                return std::nullopt;
            }
            return handoff;
        }
        case kKindPackData: {
            if (body.size() < 4) { error = "proxy: malformed session message: pack data"; return std::nullopt; }
            size_t pos = 0;
            uint32_t index = 0;
            (void)readU32Be(body, pos, index);
            PackDataMessage msg;
            msg.index = index;
            msg.bytes.assign(body.begin() + pos, body.end());
            return msg;
        }
        case kKindTransfer:
            return TransferMessage{std::string(body.begin(), body.end())};
        case kKindDisconnect:
            return DisconnectMessage{std::string(body.begin(), body.end())};
        default:
            error = "proxy: malformed session message: unknown kind";
            return std::nullopt;
    }
}

std::vector<uint8_t> buildConnectFrame(std::string_view requestJson) {
    std::vector<uint8_t> out;
    out.push_back(kKindConnect);
    out.insert(out.end(), requestJson.begin(), requestJson.end());
    return out;
}

std::vector<uint8_t> buildBatchFrame(std::span<const std::vector<uint8_t>> packets) {
    std::vector<uint8_t> out;
    out.push_back(kKindBatch);
    for (const auto& packet : packets) {
        wire::appendVarU32(out, uint32_t(packet.size()));
        out.insert(out.end(), packet.begin(), packet.end());
    }
    return out;
}

std::string buildTransferFollowConnect(std::string_view requestJson) {
    return std::string(requestJson);
}

// ---- FrameQueue -------------------------------------------------------------

bool FrameQueue::push(std::vector<uint8_t> frame) {
    std::lock_guard lock(mutex_);
    if (closed_ || queue_.size() >= capacity_) return false;
    queue_.push_back(std::move(frame));
    return true;
}

std::optional<std::vector<uint8_t>> FrameQueue::pop() {
    std::unique_lock lock(mutex_);
    // Blocking pop is avoided by the runtime's poll loop; here we return the
    // front if present. Callers that need blocking semantics use tryPop+sleep.
    if (queue_.empty()) return std::nullopt;
    auto out = std::move(queue_.front());
    queue_.pop_front();
    return out;
}

bool FrameQueue::tryPop(std::vector<uint8_t>& out) {
    std::lock_guard lock(mutex_);
    if (queue_.empty()) return false;
    out = std::move(queue_.front());
    queue_.pop_front();
    return true;
}

void FrameQueue::close() {
    std::lock_guard lock(mutex_);
    closed_ = true;
}

size_t FrameQueue::size() const {
    std::lock_guard lock(mutex_);
    return queue_.size();
}

bool FrameQueue::closed() const {
    std::lock_guard lock(mutex_);
    return closed_;
}

} // namespace obsidian::bridge
