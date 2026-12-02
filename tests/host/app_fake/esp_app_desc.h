#pragma once
// Host stand-in for the IDF application description (identity line).
#include <cstddef>
#include <cstdio>

typedef struct {
  char version[32];
} esp_app_desc_t;

inline const esp_app_desc_t* esp_app_get_description() {
  static const esp_app_desc_t desc = {"host-test"};
  return &desc;
}
inline int esp_app_get_elf_sha256(char* dst, size_t size) {
  return snprintf(dst, size, "%s", "0123456789abcdef");
}
