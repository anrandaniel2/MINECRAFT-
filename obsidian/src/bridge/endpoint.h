// Discovery of the Go core's local session endpoint.
//
// Mirrors crates/bridge/src/endpoint.rs and crates/bridge/src/contract.rs. The
// core publishes a Unix socket named session.sock in the socket directory. Paths
// that exceed the platform's sun_path limit fall back to a stable hashed name in
// /tmp, so both processes derive the same path from the same directory.
#pragma once

#include <string>
#include <string_view>

namespace obsidian::bridge {

enum class EndpointKind {
    Control,
    Session,
};

// Longest Unix socket path, in bytes, that is used directly (sun_path limit minus NUL).
inline constexpr std::size_t kMaxUnixEndpointPathBytes = 103;

// Normalizes a path lexically the way the Go and Rust cores do: drops empty and "."
// components, resolves ".." against earlier components, and keeps a leading '/'.
[[nodiscard]] std::string clean_unix_path(std::string_view path);

// Returns the endpoint path for `socket_dir`. Directories whose cleaned endpoint path
// is longer than kMaxUnixEndpointPathBytes map to "/tmp/cinnabar-<32 hex>.sock".
[[nodiscard]] std::string unix_endpoint_path(std::string_view socket_dir, EndpointKind kind);

}  // namespace obsidian::bridge
