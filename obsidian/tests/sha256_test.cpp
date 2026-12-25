// SHA-256 known-answer tests (FIPS 180-4 examples).
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "support/sha256.h"

namespace {

int failures = 0;

void check_hash(const std::string& input, const char* expected_hex, const char* what) {
    const auto digest = obsidian::support::sha256(std::as_bytes(std::span(input)));
    if (obsidian::support::to_hex(digest) != expected_hex) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++failures;
    }
}

}  // namespace

int main() {
    check_hash("",
               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
               "empty input");
    check_hash("abc",
               "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
               "abc");
    // 56 bytes: padding must spill into a second block.
    check_hash("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
               "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
               "two-block message");
    check_hash(std::string(1000000, 'a'),
               "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
               "one million 'a'");

    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return EXIT_FAILURE;
    }
    std::puts("sha256_test: all checks passed");
    return EXIT_SUCCESS;
}
