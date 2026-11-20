// Host test runner: host_tests.exe <repository root>
#include "check.h"

int main(int argc, char** argv) {
  if (argc > 1) check::root() = argv[1];
  int failedCases = 0;
  for (const auto& c : check::cases()) {
    const int before = check::failures();
    c.fn();
    const bool ok = check::failures() == before;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", c.name);
    if (!ok) ++failedCases;
  }
  std::printf("%zu tests, %d failed\n", check::cases().size(), failedCases);
  return failedCases ? 1 : 0;
}
