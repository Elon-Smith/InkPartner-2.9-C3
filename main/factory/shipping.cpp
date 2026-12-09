#include "factory/shipping.h"
#include "factory/generated.h"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>

namespace factory {
namespace {
constexpr char kPendingFile[] = "factory.pending";
constexpr char kArmedFile[] = "factory.sleeping";
// The customer's settings (config::load/save): never shipped over or waited on.
constexpr const char* kConfigFiles[] = {"config.json", "config.bak", "config.tmp"};
bool resourceValid(const std::string& path, const Resource& expected) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  uint8_t buffer[1024];
  uint32_t crc = 0xffffffffU, size = 0;
  size_t n;
  while ((n = fread(buffer, 1, sizeof(buffer), f)) != 0) {
    size += static_cast<uint32_t>(n);
    if (size > expected.size) { fclose(f); return false; }
    for (size_t i = 0; i < n; ++i) {
      crc ^= buffer[i];
      for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
    }
  }
  const bool ok = !ferror(f) && size == expected.size && (crc ^ 0xffffffffU) == expected.crc;
  return fclose(f) == 0 && ok;
}
bool absent(const std::string& path) {
  struct stat s{};
  return stat(path.c_str(), &s) != 0 && errno == ENOENT;
}
bool configPresent(const std::string& base) {
  for (const char* name : kConfigFiles)
    if (!absent(base + name)) return true;
  return false;
}
// The second line names the package that wrote the marker. A shipped board
// must keep waiting for (and accept) IO0 after a normal app-only update to a
// newer release, so only the format is checked, not this firmware's release.
bool markerValid(const char* data, size_t n) {
  constexpr char kPrefix[] = "INKPARTNER_FACTORY_V1\n";
  constexpr size_t prefix = sizeof(kPrefix) - 1;
  if (n < prefix + 2 || n > prefix + 65 || memcmp(data, kPrefix, prefix) != 0 || data[n - 1] != '\n')
    return false;
  for (size_t i = prefix; i + 1 < n; ++i) {
    const char c = data[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
          c == '.' || c == '_' || c == '-')) return false;
  }
  return true;
}
}

bool consumeMarker(const char* marker) {
  // LittleFS commits remove synchronously through its metadata-pair protocol.
  return remove(marker) == 0 && absent(marker);
}

bool armMarker(const char* pending, const char* armed) {
  struct stat s{};
  return rename(pending, armed) == 0 && absent(pending) && stat(armed, &s) == 0;
}

bool rearm(const char* root) {
  const std::string base = std::string(root) + "/";
  const std::string pending = base + kPendingFile, temp = base + "factory.tmp";
  if (configPresent(base) || !absent(pending) || !absent(base + kArmedFile)) return false;
  FILE* f = fopen(temp.c_str(), "wb");
  if (!f) return false;
  const size_t n = sizeof(kMarker) - 1;
  bool ok = fwrite(kMarker, 1, n, f) == n;
  ok = fclose(f) == 0 && ok;
  if (!ok || rename(temp.c_str(), pending.c_str()) != 0) {
    remove(temp.c_str());
    return false;
  }
  return !absent(pending);
}

bool run(const char* root, const Hooks& h, bool activate) {
  const std::string base = std::string(root) + "/";
  const std::string pending = base + kPendingFile;
  const std::string armed = base + kArmedFile;
  const bool isPending = !absent(pending), isArmed = !absent(armed);
  if (!isPending && !isArmed) return false;
  const std::string& marker = isPending ? pending : armed;
  h.begin();
  auto fail = [&](const char* why) { h.event("FAIL", why); h.sleep(); return true; };
  if (isPending && isArmed) return fail("conflicting-markers");
  if (isPending) h.event("BEGIN", "factory-first-boot");
  char data[96]{};
  FILE* f = fopen(marker.c_str(), "rb");
  if (!f) return fail("marker-unreadable");
  const size_t n = fread(data, 1, sizeof(data), f);
  const bool markerOk = !ferror(f) && n < sizeof(data) && markerValid(data, n);
  const bool closed = fclose(f) == 0;
  if (!markerOk || !closed) return fail("marker-invalid");
  if (configPresent(base)) return fail("user-config-present");
  for (const auto& resource : kResources)
    if (!resourceValid(base + resource.name, resource)) return fail(resource.name);
  if (isArmed) {
    if (activate) {
      if (!h.consume(marker.c_str())) return fail("marker-remove");
      h.event("ACTIVATED", "io0-first-use");
      return false;
    }
    h.event("WAITING", "press-right-io0");
    h.sleep();
    return true;
  }
  h.event("RESOURCES_OK", "crc32-and-size");
  if (!h.display()) return fail("panel-refresh-or-poweroff");
  h.event("DISPLAY_OK", "controller-complete");
  if (!h.arm(pending.c_str(), armed.c_str())) return fail("marker-arm");
  h.event("SLEEP_ARMED", "gpio0-first-use");
  h.sleep();
  return true;  // only reachable in tests; app treats return as a fault
}
}  // namespace factory
