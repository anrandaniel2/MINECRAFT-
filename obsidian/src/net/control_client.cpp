#include "obsidian/net/control_client.hpp"

#include <cerrno>
#include <cstring>
#include <sstream>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "obsidian/base/log.hpp"
#include "obsidian/net/frame_codec.hpp"
#include "obsidian/platform/filesystem.hpp"

namespace obsidian::net {
namespace {

base::Result<base::JsonValue> exchange(const std::string& path, std::vector<std::uint8_t> request) {
    const int handle = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (handle < 0) {
        return base::Result<base::JsonValue>{base::ErrorCode::IoFailure, "socket() failed"};
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) {
        ::close(handle);
        return base::Result<base::JsonValue>{base::ErrorCode::InvalidArgument,
                                            "control socket path too long"};
    }
    std::memcpy(address.sun_path, path.data(), path.size());
    if (::connect(handle, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        ::close(handle);
        return base::Result<base::JsonValue>{base::ErrorCode::Disconnected,
                                            "control connect failed: " + std::string(std::strerror(errno))};
    }
    std::size_t written = 0;
    while (written < request.size()) {
        const ssize_t sent = ::send(handle, request.data() + written, request.size() - written, MSG_NOSIGNAL);
        if (sent <= 0) {
            ::close(handle);
            return base::Result<base::JsonValue>{base::ErrorCode::Disconnected, "control send failed"};
        }
        written += static_cast<std::size_t>(sent);
    }
    // The core answers once and closes; read until end of stream.
    std::vector<std::uint8_t> response;
    std::uint8_t chunk[4096];
    for (;;) {
        const ssize_t received = ::recv(handle, chunk, sizeof(chunk), 0);
        if (received <= 0) {
            break;
        }
        response.insert(response.end(), chunk, chunk + received);
    }
    ::close(handle);

    std::size_t offset = 0;
    auto payload = unframe(response.data(), response.size(), offset, kMaxControlFrameLen);
    if (!payload) {
        return base::Result<base::JsonValue>{payload.error()};
    }
    auto parsed = decode_control_response(payload.value().data(), payload.value().size());
    if (!parsed) {
        return parsed;
    }
    const base::JsonValue& root = parsed.value();
    if (const base::JsonValue* error = root.find("error"); error != nullptr) {
        return base::Result<base::JsonValue>{base::ErrorCode::InvalidState,
                                            "control error: " + error->string_or("message", "unknown")};
    }
    const base::JsonValue* result = root.find("result");
    if (result == nullptr) {
        return base::Result<base::JsonValue>{base::ErrorCode::ProtocolViolation,
                                            "control response without result"};
    }
    return *result;
}

}  // namespace

base::Result<std::string> discover_control_socket(const std::string& socket_directory) {
    const std::string direct = platform::join_path(socket_directory, "control.sock");
    if (platform::file_exists(direct)) {
        return direct;
    }
    const std::string addr = platform::join_path(socket_directory, "control.addr");
    if (auto text = platform::read_text_file(addr); text) {
        std::string path = text.value();
        while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) {
            path.pop_back();
        }
        if (!path.empty()) {
            return path;
        }
    }
    return base::Result<std::string>{base::ErrorCode::NotFound,
                                     "no control socket in " + socket_directory};
}

base::Result<base::JsonValue> ControlClient::call(std::string_view method,
                                                 base::JsonValue params) const {
    static std::uint32_t next_id = 1;
    auto request = encode_control_request(next_id++, method, std::move(params));
    if (!request) {
        return base::Result<base::JsonValue>{request.error()};
    }
    return exchange(socket_path_, std::move(request.value()));
}

base::Result<ControlStatus> ControlClient::status() const {
    auto response = call("status.v1", base::JsonValue::object());
    if (!response) {
        return base::Result<ControlStatus>{response.error()};
    }
    const base::JsonValue& root = response.value();
    ControlStatus status;
    status.lifecycle = root.string_or("lifecycle", "unknown");
    const base::JsonValue* packs = root.find("packs");
    status.packs_admitted = packs == nullptr || !packs->is_object()
                                ? false
                                : packs->bool_or("admitted", false);
    const base::JsonValue* account = root.find("account");
    if (account != nullptr) {
        status.account_state = account->string_or("state", "offline");
        status.gamertag = account->string_or("gamertag", "");
        status.reason = account->string_or("reason", "");
    }
    if (const base::JsonValue* disconnect = root.find("disconnect"); disconnect != nullptr) {
        status.disconnect_reason = disconnect->string_or("reason", "");
    }
    if (const base::JsonValue* transfer = root.find("transfer"); transfer != nullptr) {
        status.transfer_host = transfer->string_or("host", "");
        status.transfer_port = static_cast<std::uint16_t>(transfer->number_or("port", 0.0f));
    }
    return status;
}

base::Status ControlClient::connect_raknet(const std::string& host_port) const {
    base::JsonValue params = base::JsonValue::object();
    params["kind"] = base::JsonValue("raknet");
    params["value"] = base::JsonValue(host_port);
    auto response = call("connect.v1", std::move(params));
    if (!response) {
        return base::Status{response.error()};
    }
    return base::Status{};
}

base::Status ControlClient::connect_realm(std::int64_t realm_id) const {
    base::JsonValue params = base::JsonValue::object();
    params["kind"] = base::JsonValue("realm");
    params["value"] = base::JsonValue(static_cast<double>(realm_id));
    auto response = call("connect.v1", std::move(params));
    if (!response) {
        return base::Status{response.error()};
    }
    return base::Status{};
}

base::Status ControlClient::sign_in_device_code() const {
    auto response = call("account_status.v1", base::JsonValue::object());
    if (!response) {
        return base::Status{response.error()};
    }
    return base::Status{};
}

base::Status ControlClient::launch_core(const std::string& core_binary,
                                        const std::string& socket_directory) const {
#if defined(__ANDROID__)
    (void)core_binary;
    (void)socket_directory;
    return base::Status{base::ErrorCode::NotSupported,
                        "Android builds run the core as a bundled library, not a child process"};
#else
    if (!platform::file_exists(core_binary)) {
        return base::Status{base::ErrorCode::NotFound, "core binary not found: " + core_binary};
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
        return base::Status{base::ErrorCode::IoFailure, "fork failed"};
    }
    if (pid == 0) {
        const std::string arg = "-socket-dir=" + socket_directory;
        ::execl(core_binary.c_str(), core_binary.c_str(), arg.c_str(),
                static_cast<char*>(nullptr));
        ::_exit(127);
    }
    OBS_INFO("net", "launched bedrock-core (pid %d)", static_cast<int>(pid));
    return base::Status{};
#endif
}

}  // namespace obsidian::net
