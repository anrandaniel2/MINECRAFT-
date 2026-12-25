// Endpoint path vectors copied from crates/bridge/src/endpoint.rs
// (unix_endpoint_lexical_normalization_matches_go and
// long_unix_socket_directory_uses_stable_length_safe_endpoint), so the C++ and
// Rust cores derive identical paths.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "bridge/endpoint.h"

namespace {

using obsidian::bridge::clean_unix_path;
using obsidian::bridge::EndpointKind;
using obsidian::bridge::unix_endpoint_path;

int failures = 0;

void expect_equal(const std::string& actual, const std::string& expected, const char* what) {
    if (actual != expected) {
        std::fprintf(stderr, "FAILED: %s\n  got:  %s\n  want: %s\n", what, actual.c_str(),
                     expected.c_str());
        ++failures;
    }
}

void normalizes_like_go_and_rust() {
    expect_equal(unix_endpoint_path("/tmp//alpha/./beta/../gamma", EndpointKind::Session),
                 "/tmp/alpha/gamma/session.sock", "dot and dotdot normalization");

    std::string repeated_parent = "/tmp/";
    for (int i = 0; i < 12; ++i) {
        repeated_parent += "segment/../";
    }
    expect_equal(unix_endpoint_path(repeated_parent, EndpointKind::Session), "/tmp/session.sock",
                 "repeated parent references collapse");

    expect_equal(clean_unix_path("/a/../../b"), "/b", "rooted path cannot climb above root");
    expect_equal(clean_unix_path("rel/../../x"), "../x", "relative path keeps leading ..");
    expect_equal(clean_unix_path(""), ".", "empty path cleans to dot");
}

void keeps_direct_paths_at_the_limit() {
    // 89 'a' segments plus "/session.sock" is 103 bytes: still direct.
    const std::string dir = "/" + std::string(89, 'a');
    expect_equal(unix_endpoint_path(dir, EndpointKind::Session), dir + "/session.sock",
                 "path of exactly 103 bytes stays direct");
}

void hashes_overlong_paths() {
    // 90 'a' segments: 104 bytes, one over the limit.
    expect_equal(unix_endpoint_path("/" + std::string(90, 'a'), EndpointKind::Session),
                 "/tmp/cinnabar-7fd044d8c1267c6c811743235894f173.sock",
                 "overlong path maps to hashed fallback");

    std::string multibyte = "/tmp/";
    for (int i = 0; i < 20; ++i) {
        multibyte += "\xe8\xb7\xaf\xe5\xbe\x84/";  // "路径/" in UTF-8
    }
    expect_equal(unix_endpoint_path(multibyte, EndpointKind::Session),
                 "/tmp/cinnabar-5c1dfe1714387b77a31b244a7b24f395.sock",
                 "multibyte overlong path hashes its UTF-8 bytes");

    std::string invalid = "/tmp/\xff/";
    invalid.append(100, 'x');
    expect_equal(unix_endpoint_path(invalid, EndpointKind::Session),
                 "/tmp/cinnabar-823775e4bae38410a0353858827b2a30.sock",
                 "non-UTF-8 bytes hash verbatim");
}

void control_and_session_names_differ() {
    expect_equal(unix_endpoint_path("/tmp/x", EndpointKind::Control), "/tmp/x/control.sock",
                 "control endpoint name");
    expect_equal(unix_endpoint_path("/tmp/x", EndpointKind::Session), "/tmp/x/session.sock",
                 "session endpoint name");
}

}  // namespace

int main() {
    normalizes_like_go_and_rust();
    keeps_direct_paths_at_the_limit();
    hashes_overlong_paths();
    control_and_session_names_differ();
    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return EXIT_FAILURE;
    }
    std::puts("endpoint_test: all checks passed");
    return EXIT_SUCCESS;
}
