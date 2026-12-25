// Control client: the JSON-RPC endpoint the core publishes with -control-status.
//
// One request per connection, 4-byte big-endian length framing, schema_version 1 responses. The
// methods are the ones docs/control-channel.md lists; this client exposes the subset the game uses
// for joining (status, connect, account status, events) and keeps the rest reachable through `call`.
#pragma once

#include <cstdint>
#include <string>

#include "obsidian/base/json.hpp"
#include "obsidian/base/result.hpp"

namespace obsidian::net {

struct ControlStatus {
    std::string lifecycle;
    bool packs_admitted = false;
    std::string account_state;
    std::string gamertag;
    std::string reason;
    std::string disconnect_reason;
    std::string transfer_host;
    std::uint16_t transfer_port = 0;
};

class ControlClient {
public:
    explicit ControlClient(std::string socket_path) : socket_path_(std::move(socket_path)) {}

    // Sends one request and returns its `result` object.
    [[nodiscard]] base::Result<base::JsonValue> call(std::string_view method,
                                                     base::JsonValue params) const;

    [[nodiscard]] base::Result<ControlStatus> status() const;
    // Asks the core to join a server; the next session connection dials it.
    [[nodiscard]] base::Status connect_raknet(const std::string& host_port) const;
    [[nodiscard]] base::Status connect_realm(std::int64_t realm_id) const;
    [[nodiscard]] base::Status sign_in_device_code() const;
    // Launches the Go core as a child process when none is running. Returns NotSupported where the
    // platform does not allow spawning (sandboxed mobile builds ship the core in-process instead).
    [[nodiscard]] base::Status launch_core(const std::string& core_binary,
                                           const std::string& socket_directory) const;

    [[nodiscard]] const std::string& socket_path() const noexcept { return socket_path_; }

private:
    std::string socket_path_;
};

// Discovers `control.sock` (or the hashed equivalent) next to the session socket.
[[nodiscard]] base::Result<std::string> discover_control_socket(const std::string& socket_directory);

}  // namespace obsidian::net
