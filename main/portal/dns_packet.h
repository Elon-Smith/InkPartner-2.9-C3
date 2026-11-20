#pragma once
#include <cstddef>
namespace portal {
std::size_t BuildDnsAnswer(const unsigned char* query, std::size_t length, unsigned char* answer, std::size_t capacity);
}
