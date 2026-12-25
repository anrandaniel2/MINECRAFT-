// Login client-data claims.
//
// Bedrock logins carry a JWT whose claims include the client's identity and capabilities. The Go
// core performs the login; the client supplies `client_data` as JSON, keyed exactly as the JWT names
// the claims, so the core can forward it untouched. This module builds that object and reads a
// device-code flow's result out of the control channel.
#pragma once

#include <string>

#include "obsidian/base/json.hpp"

namespace obsidian::net {

struct ClientIdentity {
    std::string display_name = "Obsidian";
    std::string device_os = "Android";
    std::string device_id;
    std::string language = "en_US";
    // Offline logins name themselves here; a signed-in core ignores it and joins as the account.
    bool offline = true;
};

// Builds the `client_data` object for ConnectRequest. Claim names match the reference client.
[[nodiscard]] base::JsonValue build_client_data(const ClientIdentity& identity);

}  // namespace obsidian::net
