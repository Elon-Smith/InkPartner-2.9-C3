#pragma once
#include <cstdint>
#include <string>

// "Sun, 06 Nov 1994 08:49:37 GMT" (IMF-fixdate) -> Unix seconds.
bool parseHttpDate(const std::string& text, uint32_t& unixTime);
