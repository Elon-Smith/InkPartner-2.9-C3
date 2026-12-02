#include "board/faultlog.h"

#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace faultlog {
namespace {

const char* const TAG = "faultlog";
constexpr const char* kNamespace = "ip29-diag";
constexpr const char* kKey = "faults";
constexpr const char* kInjectKey = "inject";
constexpr uint16_t kVersion = 1;
constexpr size_t kKinds = static_cast<size_t>(health::Fault::Count);

struct Log {
  uint16_t version;
  uint16_t counts[kKinds];
  uint8_t last;
  uint8_t pad;
  uint16_t lastMillivolts;
  uint32_t lastEpoch;
};

// The partition may already be initialised by Wi-Fi; it is never erased here.
bool open(nvs_open_mode_t mode, nvs_handle_t& handle) {
  const esp_err_t init = nvs_flash_init();
  if (init != ESP_OK) {
    ESP_LOGW(TAG, "NVS unavailable (0x%x)", static_cast<unsigned>(init));
    return false;
  }
  return nvs_open(kNamespace, mode, &handle) == ESP_OK;
}

bool load(Log& log) {
  log = Log{};
  log.version = kVersion;
  nvs_handle_t handle;
  if (!open(NVS_READONLY, handle)) return false;
  Log stored{};
  size_t size = sizeof(stored);
  const bool ok = nvs_get_blob(handle, kKey, &stored, &size) == ESP_OK && size == sizeof(stored) &&
                  stored.version == kVersion;
  nvs_close(handle);
  if (ok) log = stored;
  return ok;
}

}  // namespace

void record(health::Fault fault, uint32_t epoch, uint16_t millivolts) {
  const size_t kind = static_cast<size_t>(fault);
  if (fault == health::Fault::None || kind >= kKinds) return;
  Log log;
  load(log);
  if (log.counts[kind] < UINT16_MAX) ++log.counts[kind];
  log.last = static_cast<uint8_t>(kind);
  log.lastEpoch = epoch;
  log.lastMillivolts = millivolts;
  nvs_handle_t handle;
  if (!open(NVS_READWRITE, handle)) return;
  if (nvs_set_blob(handle, kKey, &log, sizeof(log)) != ESP_OK || nvs_commit(handle) != ESP_OK)
    ESP_LOGW(TAG, "fault not stored");
  nvs_close(handle);
}

void print() {
  Log log;
  load(log);
  unsigned total = 0;
  for (uint16_t count : log.counts) total += count;
  if (!total) {
    printf("IP29_DIAG/1 faults=0\n");
  } else {
    using health::Fault;
    const auto n = [&log](Fault f) { return static_cast<unsigned>(log.counts[static_cast<size_t>(f)]); };
    printf("IP29_DIAG/1 faults=%u wake_timeout=%u panic=%u wdt=%u brownout=%u panel=%u fs=%u lowbat=%u "
           "last=%s last_at=%lu last_mv=%u\n",
           total, n(Fault::WakeTimeout), n(Fault::Panic), n(Fault::Watchdog), n(Fault::Brownout),
           n(Fault::PanelTimeout), n(Fault::Filesystem), n(Fault::LowBattery),
           health::name(static_cast<Fault>(log.last)), static_cast<unsigned long>(log.lastEpoch),
           static_cast<unsigned>(log.lastMillivolts));
  }
  fflush(stdout);
}

bool injectOnce(uint8_t kind) {
  nvs_handle_t handle;
  if (!open(NVS_READWRITE, handle)) return false;
  uint8_t done = 0;
  nvs_get_u8(handle, kInjectKey, &done);
  const bool first = done != kind;
  if (first) {
    nvs_set_u8(handle, kInjectKey, kind);
    nvs_commit(handle);
  }
  nvs_close(handle);
  return first;
}

}  // namespace faultlog
