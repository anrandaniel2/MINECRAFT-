#include "test_harness.hpp"

#include <cstring>
#include <exception>

namespace obsidian::test {

std::vector<Case>& registry() {
    static std::vector<Case> cases;
    return cases;
}

int run_all(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int failures = 0;
    int ran = 0;
    for (const Case& test_case : registry()) {
        if (filter != nullptr && std::strstr(test_case.name, filter) == nullptr) {
            continue;
        }
        ++ran;
        try {
            test_case.fn();
            std::printf("  ok    %s\n", test_case.name);
        } catch (const Failure& failure) {
            ++failures;
            std::printf("  FAIL  %s\n        %s\n", test_case.name, failure.message.c_str());
        } catch (const std::exception& error) {
            ++failures;
            std::printf("  FAIL  %s\n        unexpected exception: %s\n", test_case.name,
                        error.what());
        }
    }
    std::printf("%d test(s), %d failure(s)\n", ran, failures);
    return failures == 0 ? 0 : 1;
}

}  // namespace obsidian::test

int main(int argc, char** argv) { return obsidian::test::run_all(argc, argv); }
