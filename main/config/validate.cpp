#include "config/validate.h"

#include <cstdlib>

namespace validate {

std::string trim(const std::string& value) {
  const char* space = " \t\r\n\f\v";
  const size_t first = value.find_first_not_of(space);
  if (first == std::string::npos) return "";
  const size_t last = value.find_last_not_of(space);
  return value.substr(first, last - first + 1);
}

bool location(const std::string& input) {
  const std::string value = trim(input);
  if (value.empty() || value.size() > 64) return false;
  for (unsigned char c : value)
    if (c < 0x20 || c == 0x7f) return false;
  return true;
}

bool numberText(const char* text, float minimum, float maximum) {
  if (text == nullptr || text[0] == '\0') return false;
  char* end = nullptr;
  const float number = strtof(text, &end);
  return end != text && *end == '\0' && number >= minimum && number <= maximum;
}

uint32_t fnv1a(const void* data, size_t length, uint32_t hash) {
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < length; i++) {
    hash ^= p[i];
    hash *= 16777619UL;
  }
  return hash;
}

}  // namespace validate
