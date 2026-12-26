#include "tests.hpp"

int main() {
  obsidian::tests::run_core_tests();
  obsidian::tests::run_bridge_tests();
  obsidian::tests::run_render_tests();
  if (obsidian::tests::failures() != 0) {
    std::cerr << obsidian::tests::failures() << " test check(s) failed\n";
    return 1;
  }
  std::cout << "Obsidian core and bridge tests passed\n";
  return 0;
}
