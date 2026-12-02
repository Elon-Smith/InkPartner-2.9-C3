#pragma once
// The last picture of a page that needs the network (the stock pages), kept
// as a file so a short press back to that page before its next refresh slot
// redraws it at once instead of waiting for Wi-Fi and a new download. The
// picture is exactly what a refresh would still show until then.
#include <cstddef>
#include <cstdint>

namespace frame_cache {

// Writes `<root>/page<page>.bin`: the frame plus its identity (`hash`: page,
// settings and firmware), when it was drawn and when the page is due again.
bool save(const char* root, uint8_t page, uint32_t hash, uint32_t shownAt, uint32_t until, const uint8_t* frame,
          size_t size);
// Fills `frame` when the file is intact, for `page` and `hash`, and `now` lies
// in [shownAt, until); `until` then receives the next refresh time. On false
// `frame` is left all white.
bool load(const char* root, uint8_t page, uint32_t hash, uint32_t now, uint8_t* frame, size_t size,
          uint32_t& until);

}  // namespace frame_cache
