#pragma once

#include <cmath>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace obsidian::tests {

struct Failure : std::runtime_error { using std::runtime_error::runtime_error; };
inline int& failures() { static int value = 0; return value; }
inline void check(bool condition, const char* expression, const char* file, int line) {
  if (!condition) {
    ++failures();
    std::cerr << file << ':' << line << ": check failed: " << expression << '\n';
  }
}
#define OBSIDIAN_CHECK(expression) ::obsidian::tests::check(static_cast<bool>(expression), #expression, __FILE__, __LINE__)
#define OBSIDIAN_CHECK_NEAR(a, b, epsilon) OBSIDIAN_CHECK(std::abs((a) - (b)) <= (epsilon))
#define OBSIDIAN_CHECK_THROWS(expression) do { bool obsidian_threw = false; try { (void)(expression); } catch (...) { obsidian_threw = true; } OBSIDIAN_CHECK(obsidian_threw); } while (false)

void run_core_tests();
void run_bridge_tests();
void run_render_tests();

}  // namespace obsidian::tests
