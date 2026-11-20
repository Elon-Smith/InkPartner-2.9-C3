#pragma once
// Field validation shared by config loading, the portal and the weather client.
// Pure C++ (host-tested).
#include <cstdint>
#include <string>

namespace validate {

std::string trim(const std::string& value);
bool location(const std::string& city);         // 1..64 bytes, no control chars
bool numberText(const char* text, float minimum, float maximum);

uint32_t fnv1a(const void* data, size_t length, uint32_t hash = 2166136261UL);

}  // namespace validate
