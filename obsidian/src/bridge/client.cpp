#include <obsidian/bridge/client.hpp>
#include <obsidian/bridge/contract.hpp>
#include <obsidian/core/sha256.hpp>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#else
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#endif
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

namespace obsidian::bridge {
namespace {
using core::Bytes;
using core::Json;
using core::WireError;
std::string field(const Json& j, std::string_view k) {
    if (const auto p = j.find(k))
        return std::string(p->string());
    throw WireError("missing field: " + std::string(k));
}
bool flag(const Json& j, std::string_view k) {
    if (const auto p = j.find(k))
        return p->boolean();
    return false;
}
std::uint64_t unsigned_field(const Json& j, std::string_view k) {
    if (const auto p = j.find(k))
        if (auto n = p->unsigned_integer())
            return *n;
    return 0;
}
void fields(const Json& j, std::initializer_list<std::string_view> allowed) {
    if (!j.is_object())
        throw WireError("expected JSON object");
    for (const auto& [k, v] : j.object_value())
        if (std::find(allowed.begin(), allowed.end(), k) == allowed.end())
            throw WireError("unknown field: " + k);
}
std::optional<std::array<std::uint8_t, 32>> digest(const Json& j, std::string_view name) {
    if (const auto p = j.find(name)) {
        if (p->is_null())
            return {};
        if (!p->is_array() || p->array_value().size() != 32)
            throw WireError("invalid SHA-256");
        std::array<std::uint8_t, 32> out{};
        for (std::size_t i = 0; i < 32; ++i) {
            auto n = p->array_value()[i].unsigned_integer();
            if (!n || *n > 255)
                throw WireError("invalid SHA-256 byte");
            out[i] = static_cast<std::uint8_t>(*n);
        }
        return out;
    }
    return {};
}
Bytes bytes(std::string_view text) {
    return {text.begin(), text.end()};
}
#ifdef _WIN32
std::string read_publication(const std::filesystem::path& file) {
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file)))
        throw WireError("endpoint publication is not a regular file");
    std::ifstream input(file, std::ios::binary);
    if (!input)
        throw WireError("cannot read endpoint publication");
    std::string text(129, '\0');
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(input.gcount()));
    return text;
}
#endif
#ifndef _WIN32
void close_fd(std::intptr_t fd) {
    if (fd >= 0)
        ::close(static_cast<int>(fd));
}
int error_code() {
    return errno;
}
#else
void close_fd(std::intptr_t fd) {
    if (fd >= 0)
        ::closesocket(static_cast<SOCKET>(fd));
}
int error_code() {
    return WSAGetLastError();
}
#endif
bool retry(int error) {
#ifdef _WIN32
    return error == WSAEINTR;
#else
    return error == EINTR;
#endif
}
void write_all(std::intptr_t fd, std::span<const std::uint8_t> data) {
    while (!data.empty()) {
#ifdef _WIN32
        auto n = ::send(static_cast<SOCKET>(fd), reinterpret_cast<const char*>(data.data()),
                        static_cast<int>(data.size()), 0);
#else
#ifdef MSG_NOSIGNAL
        auto n = ::send(static_cast<int>(fd), data.data(), data.size(), MSG_NOSIGNAL);
#else
        auto n = ::send(static_cast<int>(fd), data.data(), data.size(), 0);
#endif
#endif
        if (n < 0 && retry(error_code()))
            continue;
        if (n <= 0)
            throw WireError("socket write failed");
        data = data.subspan(static_cast<std::size_t>(n));
    }
}
void read_all(std::intptr_t fd, std::span<std::uint8_t> data) {
    while (!data.empty()) {
#ifdef _WIN32
        auto n = ::recv(static_cast<SOCKET>(fd), reinterpret_cast<char*>(data.data()),
                        static_cast<int>(data.size()), 0);
#else
        auto n = ::recv(static_cast<int>(fd), data.data(), data.size(), 0);
#endif
        if (n < 0 && retry(error_code()))
            continue;
        if (n <= 0)
            throw WireError("socket ended before frame was complete");
        data = data.subspan(static_cast<std::size_t>(n));
    }
}
} // namespace

std::string clean_unix_path(std::string_view path) {
    const bool rooted = !path.empty() && path[0] == '/';
    std::vector<std::string_view> parts;
    for (std::size_t pos = 0; pos < path.size();) {
        auto end = path.find('/', pos);
        if (end == std::string_view::npos)
            end = path.size();
        auto part = path.substr(pos, end - pos);
        pos = end + 1;
        if (part.empty() || part == ".")
            continue;
        if (part == "..") {
            if (!parts.empty() && parts.back() != "..")
                parts.pop_back();
            else if (!rooted)
                parts.push_back(part);
        } else
            parts.push_back(part);
    }
    std::string out = rooted ? "/" : "";
    for (auto p : parts) {
        if (!out.empty() && out.back() != '/')
            out += '/';
        out += p;
    }
    return out.empty() ? "." : out;
}
std::filesystem::path endpoint(const std::filesystem::path& directory, bool session) {
#ifdef _WIN32
    return directory / (session ? contract::SESSION_WINDOWS_ENDPOINT_NAME
                                : contract::CONTROL_WINDOWS_ENDPOINT_NAME);
#else
    const auto name =
        session ? contract::SESSION_UNIX_ENDPOINT_NAME : contract::CONTROL_UNIX_ENDPOINT_NAME;
    auto direct = clean_unix_path(directory.string() + "/" + std::string(name));
    if (direct.size() <= 103)
        return direct;
    const auto digest =
        core::sha256({reinterpret_cast<const std::uint8_t*>(direct.data()), direct.size()});
#if defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS
    return std::string("cinnabar-") + core::hex(digest).substr(0, 32) + ".sock";
#else
    return std::string("/tmp/cinnabar-") + core::hex(digest).substr(0, 32) + ".sock";
#endif
#endif
}
std::optional<std::uint16_t> windows_port(std::string_view publication) {
    if (publication.size() < 2 || publication.size() > 128 || publication.back() != '\n')
        return {};
    publication.remove_suffix(1);
    if (!publication.starts_with("127.0.0.1:"))
        return {};
    auto p = publication.substr(10);
    if (p.empty() || (p.size() > 1 && p[0] == '0'))
        return {};
    unsigned n = 0;
    for (char c : p) {
        if (c < '0' || c > '9')
            return {};
        n = n * 10 + static_cast<unsigned>(c - '0');
        if (n > 65535)
            return {};
    }
    if (!n)
        return {};
    return static_cast<std::uint16_t>(n);
}
Bytes encode_connect(const ConnectRequest& request) {
    Json j = Json::object();
    j.set("protocol", Json(request.protocol));
    if (request.join_profile_id)
        j.set("join_profile_id", Json(*request.join_profile_id));
    if (request.target) {
        Json target = Json::object();
        target.set("kind", Json(request.target->first));
        target.set("value", Json(request.target->second));
        j.set("target", std::move(target));
    }
    j.set("client_cache", Json(request.client_cache));
    j.set("client_data", request.client_data);
    auto body = j.dump();
    Bytes out{contract::KIND_CONNECT};
    out.reserve(body.size() + 1);
    for (unsigned char c : body)
        out.push_back(c);
    return out;
}
Bytes encode_batch(const std::vector<Bytes>& packets) {
    if (packets.empty())
        throw WireError("empty batch");
    Bytes out{contract::KIND_BATCH};
    for (const auto& p : packets) {
        if (p.empty() || p.size() > std::numeric_limits<std::uint32_t>::max())
            throw WireError("invalid batch packet length");
        core::append_varuint(out, static_cast<std::uint32_t>(p.size()));
        out.insert(out.end(), p.begin(), p.end());
    }
    return out;
}
std::vector<Bytes> split_batch(std::span<const std::uint8_t> body) {
    std::vector<Bytes> out;
    std::size_t offset = 0;
    while (offset < body.size()) {
        auto n = core::varuint(body.subspan(offset));
        if (!n || !n->value || n->value > body.size() - offset - n->size)
            throw WireError("invalid batch packet length");
        offset += n->size;
        out.emplace_back(body.begin() + offset, body.begin() + offset + n->value);
        offset += n->value;
    }
    if (out.empty())
        throw WireError("empty batch");
    return out;
}
Message decode_core(std::span<const std::uint8_t> frame) {
    if (frame.empty())
        throw WireError("empty frame");
    auto body = frame.subspan(1);
    switch (frame[0]) {
    case contract::KIND_HANDOFF: {
        if (body.size() < 4)
            throw WireError("handoff without metadata length");
        auto n = core::big32(body);
        if (n > body.size() - 4)
            throw WireError("handoff metadata length");
        if (n == body.size() - 4)
            throw WireError("handoff without StartGame");
        auto j = Json::parse(core::as_text(body.subspan(4, n)));
        fields(j, {"pack_stream", "identity", "client_cache", "packs_required", "packs",
                   "trace_conn"});
        Handoff h;
        h.pack_stream = unsigned_field(j, "pack_stream");
        h.trace_conn = unsigned_field(j, "trace_conn");
        h.client_cache = flag(j, "client_cache");
        h.packs_required = flag(j, "packs_required");
        auto& id = j.at("identity");
        fields(id, {"display_name", "xuid", "uuid"});
        h.identity = {field(id, "display_name"), field(id, "xuid"), field(id, "uuid")};
        if (auto p = j.find("packs")) {
            if (!p->is_array())
                throw WireError("packs is not an array");
            for (const auto& item : p->array_value()) {
                fields(item,
                       {"sha256", "uuid", "version", "sub_pack", "content_key", "size", "cache"});
                Pack pack;
                pack.sha256 = digest(item, "sha256");
                pack.uuid = field(item, "uuid");
                pack.version = field(item, "version");
                pack.sub_pack = field(item, "sub_pack");
                pack.content_key = field(item, "content_key");
                (void)core::base64_decode(pack.content_key);
                pack.size = unsigned_field(item, "size");
                if (auto cache = item.find("cache")) {
                    if (!cache->is_null()) {
                        fields(*cache, {"path", "sha256"});
                        pack.cache_path = field(*cache, "path");
                        pack.cache_sha256 = digest(*cache, "sha256");
                    }
                }
                h.packs.push_back(std::move(pack));
            }
        }
        h.startup = split_batch(body.subspan(4 + n));
        auto last = core::varuint(h.startup.back());
        if (!last || (last->value & 0x3ff) != contract::START_GAME_PACKET_ID)
            throw WireError("handoff startup does not end with StartGame");
        return h;
    }
    case contract::KIND_PACK_DATA: {
        if (body.size() <= 4)
            throw WireError("pack data without bytes");
        return PackData{core::big32(body), Bytes(body.begin() + 4, body.end())};
    }
    case contract::KIND_BATCH:
        return Batch{split_batch(body)};
    case contract::KIND_TRANSFER: {
        auto j = Json::parse(core::as_text(body));
        fields(j, {"address", "port", "reload_world"});
        auto port = unsigned_field(j, "port");
        if (port > 65535)
            throw WireError("transfer port outside range");
        return Transfer{field(j, "address"), static_cast<std::uint16_t>(port),
                        flag(j, "reload_world")};
    }
    case contract::KIND_DISCONNECT: {
        auto j = Json::parse(core::as_text(body));
        fields(j, {"reason", "message", "filtered_message", "hide_screen"});
        auto reason = j.at("reason").integer();
        if (!reason || *reason < std::numeric_limits<std::int32_t>::min() ||
            *reason > std::numeric_limits<std::int32_t>::max())
            throw WireError("invalid disconnect reason");
        return Disconnect{static_cast<std::int32_t>(*reason), field(j, "message"),
                          field(j, "filtered_message"), flag(j, "hide_screen")};
    }
    default:
        throw WireError("unknown message kind");
    }
}
Bytes control_request(std::string_view method, const Json* params, std::uint64_t id) {
    Json j = Json::object();
    j.set("jsonrpc", Json(contract::JSON_RPC_VERSION));
    j.set("id", Json(id));
    j.set("method", Json(method));
    if (params)
        j.set("params", *params);
    auto text = j.dump();
    return bytes(text);
}

Socket::~Socket() {
    close();
}
Socket::Socket(Socket&& other) noexcept : fd_(other.fd_) {
    other.fd_ = -1;
}
Socket& Socket::operator=(Socket&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = other.fd_;
        other.fd_ = -1;
    }
    return *this;
}
void Socket::close() {
    if (fd_ >= 0)
        close_fd(fd_);
    fd_ = -1;
}
Socket Socket::connect(const std::filesystem::path& directory, bool session) {
    auto path = endpoint(directory, session);
#ifdef _WIN32
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data))
        throw WireError("WSAStartup failed");
    auto port = windows_port(read_publication(path));
    if (!port)
        throw WireError("invalid endpoint publication");
    SOCKET fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == INVALID_SOCKET)
        throw WireError("socket failed");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(*port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        close_fd(fd);
        throw WireError("endpoint connection failed");
    }
    BOOL yes = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof(yes));
    return Socket(static_cast<std::intptr_t>(fd));
#else
    auto fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        throw WireError("socket failed");
#ifdef SO_NOSIGPIPE
    int no_pipe = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &no_pipe, sizeof(no_pipe));
#endif
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    auto path_text = path.string();
    if (path_text.size() >= sizeof(address.sun_path)) {
        close_fd(fd);
        throw WireError("Unix socket path too long");
    }
    std::memcpy(address.sun_path, path_text.data(), path_text.size());
    if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        close_fd(fd);
        throw WireError("endpoint connection failed: " + path_text);
    }
    for (int opt : {SO_SNDBUF, SO_RCVBUF}) {
        int n = 4 * 1024 * 1024;
        while (n > 64 * 1024) {
            if (::setsockopt(fd, SOL_SOCKET, opt, &n, sizeof(n)) == 0)
                break;
            n /= 2;
        }
    }
    return Socket(fd);
#endif
}
void Socket::send(std::span<const std::uint8_t> payload, std::size_t maximum) {
    auto data = core::frame(payload, maximum);
    write_all(fd_, data);
}
Bytes Socket::receive(std::size_t maximum) {
    std::array<std::uint8_t, 4> header{};
    read_all(fd_, header);
    auto size = core::frame_length(header, maximum);
    Bytes data(size);
    read_all(fd_, data);
    return data;
}
std::optional<Bytes> Socket::poll(std::size_t maximum, std::chrono::milliseconds timeout) {
    if (fd_ < 0)
        throw WireError("socket is closed");
#ifdef _WIN32
    WSAPOLLFD p{};
    p.fd = static_cast<SOCKET>(fd_);
    p.events = POLLIN;
    auto ready = WSAPoll(&p, 1, static_cast<int>(timeout.count()));
    if (ready < 0 && retry(error_code()))
        return poll(maximum, timeout);
#else
    pollfd p{};
    p.fd = static_cast<int>(fd_);
    p.events = POLLIN;
    auto ready = ::poll(&p, 1, static_cast<int>(timeout.count()));
    if (ready < 0 && retry(error_code()))
        return poll(maximum, timeout);
#endif
    if (ready < 0)
        throw WireError("socket poll failed");
    if (!ready)
        return {};
    return receive(maximum);
}
Json Control::call(std::string_view method, const Json* params) const {
    auto s = Socket::connect(directory_, false);
    s.send(control_request(method, params), contract::CONTROL_MAX_FRAME_LEN);
    auto data = s.poll(contract::CONTROL_MAX_FRAME_LEN, std::chrono::seconds(2));
    if (!data)
        throw WireError("control response timed out");
    auto j = Json::parse(core::as_text(*data));
    if (auto error = j.find("error"))
        if (!error->is_null())
            throw WireError("core RPC: " + std::string(error->at("message").string()));
    if (auto v = j.find("jsonrpc"))
        if (v->string() != contract::JSON_RPC_VERSION)
            throw WireError("invalid JSON-RPC version");
    if (auto id = j.find("id"))
        if (id->unsigned_integer() != kRequestId)
            throw WireError("invalid JSON-RPC ID");
    if (auto v = j.find("result"))
        return *v;
    throw WireError("control response has no result");
}
Json Control::status() const {
    return call(contract::METHOD_STATUS);
}

} // namespace obsidian::bridge
