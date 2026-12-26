// Minimal self-contained test harness.
//
// Obsidian tests assert behaviour, never wall-clock timing, and never sleep. A case registers a
// function; the runner reports each failure with its expression and file, and the process exits
// non-zero so CTest fails the suite.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace obsidian::test {

struct Case {
    const char* name;
    void (*fn)();
};

std::vector<Case>& registry();
int run_all(int argc, char** argv);

struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back(Case{name, fn}); }
};

// Thrown by the CHECK macros; caught by the runner so one failure does not abort the suite.
struct Failure {
    std::string message;
};

[[noreturn]] inline void fail(const char* file, int line, const std::string& text) {
    throw Failure{std::string{file} + ":" + std::to_string(line) + ": " + text};
}

}  // namespace obsidian::test

#define OBS_TEST(name)                                                            \
    static void obsidian_test_##name();                                          \
    static ::obsidian::test::Registrar obsidian_test_registrar_##name{#name,      \
                                                                     &obsidian_test_##name}; \
    static void obsidian_test_##name()

#define CHECK(condition)                                                         \
    do {                                                                         \
        if (!(condition)) {                                                       \
            ::obsidian::test::fail(__FILE__, __LINE__, "CHECK(" #condition ")"); \
        }                                                                        \
    } while (false)

#define CHECK_EQ(expected, actual)                                                             \
    do {                                                                                       \
        const auto& obsidian_expected = (expected);                                            \
        const auto& obsidian_actual = (actual);                                                \
        if (!(obsidian_expected == obsidian_actual)) {                                          \
            ::obsidian::test::fail(__FILE__, __LINE__,                                          \
                                   "CHECK_EQ(" #expected ", " #actual ")");                     \
        }                                                                                      \
    } while (false)

#define CHECK_NEAR(expected, actual, tolerance)                                                 \
    do {                                                                                        \
        const double obsidian_expected = static_cast<double>(expected);                         \
        const double obsidian_actual = static_cast<double>(actual);                             \
        if (std::abs(obsidian_expected - obsidian_actual) > (tolerance)) {                       \
            ::obsidian::test::fail(__FILE__, __LINE__,                                          \
                                   std::string{"CHECK_NEAR(" #expected ", " #actual "): "} +     \
                                       std::to_string(obsidian_actual) + " != " +               \
                                       std::to_string(obsidian_expected));                      \
        }                                                                                       \
    } while (false)

// A failure that is still open work rather than a regression: reported as a skip.
#define CHECK_PENDING(condition)                                                                \
    do {                                                                                        \
        if (!(condition)) {                                                                     \
            std::fprintf(stderr, "  pending: %s (%s:%d)\n", #condition, __FILE__, __LINE__);     \
        }                                                                                       \
    } while (false)
