#include "bridge/endpoint.h"

#include <cstddef>
#include <vector>

#include "support/sha256.h"

namespace obsidian::bridge {
namespace {

constexpr std::string_view kFallbackDir = "/tmp/";

std::string_view endpoint_name(EndpointKind kind) {
    switch (kind) {
        case EndpointKind::Control:
            return "control.sock";
        case EndpointKind::Session:
            return "session.sock";
    }
    return "session.sock";
}

}  // namespace

std::string clean_unix_path(std::string_view path) {
    const bool rooted = !path.empty() && path.front() == '/';
    std::vector<std::string_view> components;
    std::size_t start = 0;
    while (start <= path.size()) {
        std::size_t end = path.find('/', start);
        if (end == std::string_view::npos) {
            end = path.size();
        }
        const std::string_view component = path.substr(start, end - start);
        start = end + 1;
        if (component.empty() || component == ".") {
            continue;
        }
        if (component == "..") {
            if (!components.empty() && components.back() != "..") {
                components.pop_back();
            } else if (!rooted) {
                components.push_back(component);
            }
            continue;
        }
        components.push_back(component);
    }

    std::string clean;
    clean.reserve(path.size());
    if (rooted) {
        clean.push_back('/');
    }
    for (const auto component : components) {
        if (!clean.empty() && clean.back() != '/') {
            clean.push_back('/');
        }
        clean.append(component);
    }
    if (clean.empty()) {
        clean.push_back('.');
    }
    return clean;
}

std::string unix_endpoint_path(std::string_view socket_dir, EndpointKind kind) {
    std::string joined(socket_dir);
    if (!socket_dir.empty()) {
        joined.push_back('/');
    }
    joined.append(endpoint_name(kind));
    std::string direct = clean_unix_path(joined);
    if (direct.size() <= kMaxUnixEndpointPathBytes) {
        return direct;
    }
    const auto digest = support::sha256(std::as_bytes(std::span(direct)));
    std::string hashed(kFallbackDir);
    hashed.append("cinnabar-");
    hashed.append(support::to_hex(digest).substr(0, 32));
    hashed.append(".sock");
    return hashed;
}

}  // namespace obsidian::bridge
