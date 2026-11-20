#pragma once
// Minimal host test harness: TEST(name) { CHECK(cond); }
#include <cstdio>
#include <string>
#include <vector>

namespace check {

struct Case {
  const char* name;
  void (*fn)();
};

inline std::vector<Case>& cases() {
  static std::vector<Case> all;
  return all;
}
inline int& failures() {
  static int count = 0;
  return count;
}
// Repository root, from argv[1].
inline std::string& root() {
  static std::string path = ".";
  return path;
}
inline std::string path(const std::string& relative) { return root() + "/" + relative; }

struct Registrar {
  Registrar(const char* name, void (*fn)()) { cases().push_back({name, fn}); }
};

}  // namespace check

#define TEST(name)                                              \
  static void name();                                           \
  static check::Registrar registrar_##name(#name, name);        \
  static void name()

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::fprintf(stderr, "  %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
      ++check::failures();                                                       \
    }                                                                            \
  } while (0)
