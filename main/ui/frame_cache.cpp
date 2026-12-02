#include "ui/frame_cache.h"

#include <cstdio>
#include <cstring>

namespace frame_cache {
namespace {

constexpr char kMagic[4] = {'I', 'P', 'F', '1'};
// Longest gap between two stock refresh slots (Friday close to Monday open,
// or a holiday) is under four days; anything longer is not trusted.
constexpr uint32_t kMaxSpanSeconds = 4 * 86400;

struct Header {
  char magic[4];
  uint32_t page;
  uint32_t hash;
  uint32_t shownAt;
  uint32_t until;
  uint32_t size;
  uint32_t sum;
};

uint32_t checksum(const uint8_t* data, size_t size) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < size; ++i) h = (h ^ data[i]) * 16777619u;
  return h;
}

// False when the path does not fit (never a shortened, shared name).
bool pathFor(char (&out)[160], const char* root, uint8_t page) {
  const int n = snprintf(out, sizeof(out), "%s/page%u.bin", root, static_cast<unsigned>(page));
  return n > 0 && static_cast<size_t>(n) < sizeof(out);
}

}  // namespace

bool save(const char* root, uint8_t page, uint32_t hash, uint32_t shownAt, uint32_t until, const uint8_t* frame,
          size_t size) {
  Header h{};
  memcpy(h.magic, kMagic, sizeof(kMagic));
  h.page = page;
  h.hash = hash;
  h.shownAt = shownAt;
  h.until = until;
  h.size = static_cast<uint32_t>(size);
  h.sum = checksum(frame, size);
  char path[160];
  if (!pathFor(path, root, page)) return false;
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  const bool written = fwrite(&h, 1, sizeof(h), f) == sizeof(h) && fwrite(frame, 1, size, f) == size;
  return fclose(f) == 0 && written;
}

bool load(const char* root, uint8_t page, uint32_t hash, uint32_t now, uint8_t* frame, size_t size,
          uint32_t& until) {
  char path[160];
  FILE* f = pathFor(path, root, page) ? fopen(path, "rb") : nullptr;
  if (!f) {
    memset(frame, 0xff, size);
    return false;
  }
  Header h{};
  bool ok = fread(&h, 1, sizeof(h), f) == sizeof(h) && memcmp(h.magic, kMagic, sizeof(kMagic)) == 0 &&
            h.page == page && h.hash == hash && h.size == size && h.shownAt <= now && now < h.until &&
            h.until - h.shownAt <= kMaxSpanSeconds;
  ok = ok && fread(frame, 1, size, f) == size && checksum(frame, size) == h.sum;
  fclose(f);
  if (!ok) {
    memset(frame, 0xff, size);
    return false;
  }
  until = h.until;
  return true;
}

}  // namespace frame_cache
