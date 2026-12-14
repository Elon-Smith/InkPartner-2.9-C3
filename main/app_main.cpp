// Weather station e-paper firmware: wake -> (clock | weather | portal) -> deep sleep.
//
// Every wake is one pass through app_main and ends in deep sleep:
//  * Minute wake (clock shown, time trusted, nothing due): redraw the clock
//    only, using the RTC-retained settings - no filesystem, no radio.
//  * Weather wake (interval due / cold boot / clock frame lost): mount the
//    filesystem, load /config.json, connect, fetch weather.com.cn, full refresh.
//  * Portal (three-second hold, or no usable configuration): open access
//    point and settings page for ten minutes.
// The configured pages (weather, calendar, stock chart, stock list) and the
// custom pages compiled from main/custom (kit/runtime.h) take turns on a short
// press. Only the weather page has the minute clock; the calendar and custom
// pages redraw locally on their own schedule (no network beyond a daily NTP),
// the stock pages in trading sessions, all through the same due time
// (nextWeather) and full-refresh path.
#include "sdkconfig.h"
#if CONFIG_WEATHER_DIAGNOSTICS
#define LOG_LOCAL_LEVEL ESP_LOG_INFO
#endif
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

#include "board/battery.h"
#include "board/battery_level.h"
#include "board/board.h"
#include "board/button.h"
#include "board/faultlog.h"
#include "board/health.h"
#include "board/power.h"
#include "board/retained.h"
#include "board/trace.h"
#include "calendar/cn_calendar.h"
#include "config/app_config.h"
#include "epd/canvas.h"
#include "epd/panel.h"
#include "epd/spi_bus.h"
#include "esp_app_desc.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net/clock_drift.h"
#include "net/http_date.h"
#include "net/https.h"
#include "net/time_sync.h"
#include "net/wifi.h"
#include "news/news.h"
#include "portal/portal.h"
#include "sdkconfig.h"
#include "stock/stock.h"
#include "ui/layout.h"
#include "ui/feature_pages.h"
#include "ui/frame_cache.h"
#include "ui/pages.h"
#include "ui/power_screens.h"
#include "factory/shipping.h"
#include "factory/generated.h"
#include "kit/runtime.h"
#include "weather/backoff.h"
#include "weather/snapshot.h"
#include "weather/weather.h"

namespace {

const char* const TAG = "app";
constexpr const char* kFsRoot = "/fs";
constexpr uint32_t kWakeBudgetMs = 75000;
constexpr uint32_t kPortalTimeoutMs = 10 * 60 * 1000;
constexpr uint32_t kFaultSleepSeconds = 3600;
constexpr uint32_t kLowBatteryCheckSeconds = 6 * 3600;  // voltage only, no radio or panel
constexpr uint8_t kBrownoutsBeforeStop = 2;
constexpr uint32_t kNtpTimeoutMs = 3000;
constexpr uint32_t kNtpIntervalSeconds = 6 * 3600;
constexpr uint32_t kWeatherOnlyWakeSeconds = 1800;
constexpr uint32_t kMinTrustedUnix = 1609459200;  // 2021-01-01
constexpr uint32_t kCalendarNtpSeconds = 24 * 3600;  // the calendar only needs the date
constexpr uint32_t kStockBudgetMs = 20000;
constexpr uint16_t kStockBackoffMinutes = 30;
constexpr uint8_t kModel2in9d = static_cast<uint8_t>(epd::Model::Epd2in9d);
#if CONFIG_WEATHER_EPD_LIGHT_SLEEP
constexpr bool kEpdLightSleep = true;
#else
constexpr bool kEpdLightSleep = false;
#endif

epd::SpiBus bus({board::kEpdSclk, board::kEpdMosi, board::kEpdCs, board::kEpdDc, board::kEpdRst,
                 board::kEpdBusy});
epd::Wx29Panel wx29(bus);
// Board1 has constant USB supply. Compare POWER_OFF standby against controller
// deep sleep for post-refresh darkening; MCU minute deep sleep is unchanged.
epd::Epd2in9dPanel panel2in9d(bus, epd::Epd2in9dPanel::IdleMode::PowerOffStandby);
epd::Canvas canvas(kFsRoot);

RetainedState& st() { return retained::state(); }

// ---------------------------------------------------------------- helpers

bool clockTrusted() { return st().timeValid && timesync::now() >= kMinTrustedUnix; }

bool usesDClock() { return st().model == kModel2in9d && st().showTime == 1; }

bool dRecoveryNeeded() { return usesDClock() && (!st().clockFrameReady || !panel2in9d.hasClockFrame()); }

bool canUpdateClock() {
  return st().settingsValid && st().showTime == 1 && clockTrusted() && st().clockFrameReady && !dRecoveryNeeded();
}

bool weatherPage() { return st().page == static_cast<uint8_t>(Page::Weather); }

bool windowOpen(uint32_t now, uint32_t offset = 0) {
  if (!weatherPage()) return true;   // other pages schedule their own refreshes
  if (!clockTrusted()) return true;  // an unknown clock must reach NTP
  const int hour = timesync::local(now + offset).hour;
  return hour >= st().startHour && hour < st().endHour;
}

// Seconds until the weather hours open again (0 while open or unknown).
uint32_t secondsUntilWindow(uint32_t now) {
  if (windowOpen(now)) return 0;
  const auto lt = timesync::local(now);
  const uint32_t since = static_cast<uint32_t>(lt.hour * 3600 + lt.minute * 60 + lt.second);
  const uint32_t start = static_cast<uint32_t>(st().startHour) * 3600U;
  return start > since ? start - since : 86400U - since + start;
}

// Clock digits to show at `now`. Wakes are aimed at second 1; within the last
// two seconds of a minute show the minute that is about to start.
uint32_t displayTime(uint32_t now) {
  const int second = timesync::local(now).second;
  return second >= 58 ? now + static_cast<uint32_t>(60 - second) : now;
}

void clockDigits(uint32_t t, char out[4]) {
  const auto lt = timesync::local(t);
  out[0] = static_cast<char>('0' + lt.hour / 10);
  out[1] = static_cast<char>('0' + lt.hour % 10);
  out[2] = static_cast<char>('0' + lt.minute / 10);
  out[3] = static_cast<char>('0' + lt.minute % 10);
}

// Time whose minute was drawn on the panel during this wake (0: none).
uint32_t drawnClock = 0;

uint32_t minuteStart(uint32_t t) { return t - static_cast<uint32_t>(timesync::local(t).second); }

// The minute to show at `now` is already on the panel from this wake.
bool clockShown(uint32_t now) { return drawnClock && minuteStart(drawnClock) == minuteStart(displayTime(now)); }

uint32_t secondsToNextMinute(uint32_t now) {
  const uint32_t shown = displayTime(now);
  // A full refresh (about 3.6 s) that ended after a minute boundary, or a
  // clock correction, left another minute on the panel: redraw right away
  // instead of keeping the old minute until the next one starts.
  if (drawnClock && minuteStart(drawnClock) != minuteStart(shown)) return 1;
  return (shown - now) + static_cast<uint32_t>(60 - timesync::local(shown).second) + 1;
}

uint32_t weatherWaitSeconds(uint32_t now) {
  const WeatherBackoff& b = st().weather;
  if (b.failureCount == 0) return 0;
  if (b.retryNotBefore == UINT32_MAX) return 3600;
  const int32_t left = static_cast<int32_t>(b.retryNotBefore - now);
  return left > 0 ? static_cast<uint32_t>(left) : 0;
}

uint32_t networkWaitSeconds(uint32_t now) {
  const NetworkRetry& r = st().network;
  if (r.failures == 0) return 0;
  if (!clockTrusted()) return backoff::networkRetrySeconds(r.failures);
  const int32_t left = static_cast<int32_t>(r.dueUnix - now);
  return left > 0 ? static_cast<uint32_t>(left) : 0;
}

// Local day (days since 1970-01-01, UTC+8) of a Unix time.
int32_t localDay(uint32_t t) {
  const cal::Date d = cal::localDate(t);
  return cal::daysFromCivil(d.year, d.month, d.day);
}

// Seconds to just after the next local midnight.
uint32_t secondsToNextDay(uint32_t now) { return cal::nextLocalMidnight(now) + 5 - now; }

// The weather picture on the panel shows an earlier day: midnight passed
// without a download. It is redrawn from what the device has.
bool weatherDayStale(uint32_t now) { return weatherPage() && st().weatherDay && localDay(now) > st().weatherDay; }

// The saved network was not found (offline::Mode) and its next try is not
// due yet. Only the weather page waits on it; the other pages keep their own
// schedule meanwhile.
bool offlineWaiting(uint32_t now) {
  return weatherPage() && st().offline.mode != offline::Mode::Normal && !offline::retryDue(st().offline, now);
}
bool offlineRetryDue(uint32_t now) { return weatherPage() && offline::retryDue(st().offline, now); }

// The current page's refresh is due on this wake: forced, its next refresh
// time, or the network retry, inside the weather hours (which only bind the
// weather page); for the weather page with the saved network missing, its
// hourly retry.
bool refreshDue(uint32_t now) {
  const RetainedState& s = st();
  if (weatherPage() && s.offline.mode != offline::Mode::Normal) return offline::retryDue(s.offline, now);
  const bool due = s.forceWeather || (s.network.failures ? static_cast<int32_t>(now - s.network.dueUnix) >= 0
                                                         : static_cast<int32_t>(now - s.nextWeather) >= 0);
  return due && windowOpen(now);
}

// Pages chosen in the setup page that can be shown (the phone-set pages need
// their content filled in), plus the compiled custom pages.
std::vector<uint8_t> pageOrder(const AppConfig& c) {
  std::vector<uint8_t> ready;
  for (uint8_t p : c.pages) if (config::pageReady(c, p)) ready.push_back(p);
  return kit::rotation(ready);
}

bool pageEnabled(const std::vector<uint8_t>& order, uint8_t page) {
  for (uint8_t p : order) if (p == page) return true;
  return false;
}

// Backoff identity per page: weather keeps the location hash; stock pages add
// the page and codes, so a quote failure never delays weather and vice versa.
uint32_t pageHash(const AppConfig& c, uint8_t page) {
  uint32_t hash = c.weatherHash();
  if (page == static_cast<uint8_t>(Page::Weather)) return hash;
  hash = (hash ^ page) * 16777619u;
  for (const auto& code : c.stocks) for (char ch : code) hash = (hash ^ static_cast<uint8_t>(ch)) * 16777619u;
  return hash;
}

void adoptSettings(const AppConfig& c) {
  RetainedState& s = st();
  s.settingsValid = true;
  const auto order = pageOrder(c);
  if (!pageEnabled(order, s.page)) s.page = order.front();
  s.model = c.epdModel;
  // The minute clock belongs to the weather page only.
  s.showTime = weatherPage() ? c.showTime : 0;
  s.startHour = c.startHour;
  s.endHour = c.endHour;
  s.sleepMinutes = c.sleepMinutes;
  s.weatherHash = pageHash(c, s.page);
  // Several pages: presses during an update each move one more page.
  button::setQueueShorts(order.size() >= 2);
}

// Set when a short press moved to another page during this wake: the page is
// then shown at once from what the device already has where possible.
bool navigated = false;

// Short press(es): `steps` pages on, refreshed right away.
void advancePage(const AppConfig& c, size_t steps) {
  const auto order = pageOrder(c);
  if (order.size() < 2) return;
  navigated = true;
  size_t i = 0;
  while (i < order.size() && order[i] != st().page) ++i;
  st().page = order[(i + steps) % order.size()];
  st().forceWeather = true;
  adoptSettings(c);
  ESP_LOGI(TAG, "page: %u", static_cast<unsigned>(st().page));
}

bool mountFilesystem() {
  esp_vfs_littlefs_conf_t conf = {};
  conf.base_path = kFsRoot;
  conf.partition_label = "spiffs";  // partition name kept from the Arduino firmware
  conf.format_if_mount_failed = false;  // never format user fonts/config
  const esp_err_t err = esp_vfs_littlefs_register(&conf);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "LittleFS mount failed: %s", esp_err_to_name(err));
    return false;
  }
  size_t total = 0, used = 0;
  esp_littlefs_info("spiffs", &total, &used);
  ESP_LOGI(TAG, "LittleFS mounted: %u/%u bytes used", unsigned(used), unsigned(total));
  return true;
}

// ---------------------------------------------------------------- display

epd::Panel& panelFor(uint8_t model) {
  if (model == kModel2in9d) return panel2in9d;
  return wx29;
}

// Panel for pages drawn before a configuration names one (setup, factory,
// fallback pages). A fixed 2.9D here left an A01 blank during first setup:
// the 2.9D protocol (other commands, opposite BUSY polarity) does not drive
// it. Probed at most once per wake, at the 2.9D clock; reset in app_main.
int detectedModel = -1;
uint8_t unconfiguredModel() {
  if (detectedModel < 0) {
    ESP_ERROR_CHECK(bus.begin(CONFIG_WEATHER_EPD_2IN9D_SPI_HZ));
    bus.setIdleHook(nullptr);
    detectedModel = static_cast<int>(epd::detectModel(bus));
    bus.end();
  }
  return static_cast<uint8_t>(detectedModel);
}

void beginPanel(uint8_t model) {
  const int hz = model == kModel2in9d ? CONFIG_WEATHER_EPD_2IN9D_SPI_HZ : CONFIG_WEATHER_EPD_WX29_SPI_HZ;
  // Cleared by finishPanel. If this wake dies in between (crash, watchdog,
  // brownout), the next boot powers the panel off before anything else.
  health::panelBusy(model);
  ESP_ERROR_CHECK(bus.begin(hz));
  // The MCU light-sleeps through the 2.9D's BUSY waits and long delays
  // instead of polling at 160 MHz (Watchy/GxEPD2 busy-callback strategy).
  // Never while Wi-Fi runs: the portal draws its page with the AP up. WX29
  // keeps its original waits.
  const bool sleepWaits = kEpdLightSleep && model == kModel2in9d && !wifi::running();
  bus.setIdleHook(sleepWaits ? power::lightSleep : nullptr);
}

// Machine-readable identity for the update tools (no credentials or IDs):
// firmware version, ELF digest, digest and count of the main/custom pages.
void printIdentity() {
  char elf[9] = "";
  esp_app_get_elf_sha256(elf, sizeof(elf));
  printf("IP29_ID/1 fw=%s kit=1 elf=%s custom=%s n=%u\n", esp_app_get_description()->version, elf,
         kit::customHash(), static_cast<unsigned>(kit::customCount()));
  fflush(stdout);
}
// Screen model and page rotation once the configuration is known.
void printConfigIdentity(const AppConfig* cfg) {
  if (cfg) printf("IP29_CONFIG/1 screen=%s rotation=%s\n", cfg->epdType.c_str(), kit::rotationLabel(pageOrder(*cfg)).c_str());
  else printf("IP29_CONFIG/1 screen=none rotation=\n");
  fflush(stdout);
}

void factoryEvent(const char* event, const char* detail) {
  uint8_t mac[6]{};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  printf("IP29_FACTORY/1 {\"event\":\"%s\",\"detail\":\"%s\",\"release\":\"%s\","
         "\"resources\":\"%s\",\"artwork\":\"%s\","
         "\"mac\":\"%02x%02x%02x%02x%02x%02x\"}\n",
         event, detail, factory::kRelease, factory::kResourceVersion, factory::kArtworkVersion,
         mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  fflush(stdout);
}
[[noreturn]] void factorySleep() { bus.end(); power::deepSleepShipping(); }
void factoryTimeout() { factoryEvent("FAIL", "factory-timeout"); factorySleep(); }
void factoryBegin() { power::armWatchdog(kWakeBudgetMs, factoryTimeout); }
bool factoryDisplay() {
  memcpy(canvas.buffer(), factory::kShippingFrame, sizeof(factory::kShippingFrame));
  const uint8_t model = unconfiguredModel();
  epd::Panel& panel = panelFor(model);
  beginPanel(model);
  panel.initFull();
  if (!panel.timedOut()) panel.displayFull(canvas.buffer());
  const bool refreshed = !panel.timedOut();
  const bool off = panel.sleep();
  bus.end();
  health::panelIdle();  // one bounded power-off has run, as in finishPanel
  return refreshed && off && !panel.timedOut();
}
// Set when this wake removed the label page's marker (the first IO0 press).
bool factoryActivated = false;
bool consumeFactoryMarker(const char* marker) {
  factoryActivated = factory::consumeMarker(marker);
  return factoryActivated;
}
const factory::Hooks factoryHooks{factoryBegin, factoryDisplay, factoryEvent, factorySleep,
                                  consumeFactoryMarker, factory::armMarker};

[[noreturn]] void sleepButtonOnly() {
  st().clockFrameReady = false;
  wifi::stop();
  bus.end();
  power::deepSleepButton();
}

[[noreturn]] void sleepFor(uint32_t seconds) {
  if (st().setupRequired) sleepButtonOnly();
  const uint32_t now = timesync::now();
  if (weatherPage() && st().offline.mode != offline::Mode::Normal) {
    const auto left = offline::remaining(st().offline, now);
    if (seconds > left) seconds = left;
  }
  // A weather picture on the panel is redrawn for the new day at midnight.
  if (weatherPage() && st().weatherDay && clockTrusted() && seconds > secondsToNextDay(now))
    seconds = secondsToNextDay(now);
  bus.end();
  power::deepSleep(seconds);
}

// Re-enter the app dispatcher through a 1ms deep sleep after network handles
// have been released. This avoids recursive portal/weather calls and carries
// the event over atomically with the sleep-boundary input snapshot.
void yieldToSetup() {
  if (!button::cancellation().requested()) return;
  wifi::stop();
  bus.end();
  power::deepSleep(0);
}

// The expiry itself is handled in board/power.cpp without touching the
// panel or the radio; the next boot finishes the job (see app_main).
void armWakeBudget(uint32_t ms) { power::armWatchdog(ms); }

[[noreturn]] void faultSleep(const char* reason) {
  ESP_LOGE(TAG, "%s; safe sleep", reason);
  trace::path("fault");
  trace::result(reason);
  st().forceWeather = true;
  sleepFor(kFaultSleepSeconds);
}

battery::Reading supply;
// Kept where it can be read later over USB (IP29_DIAG on a cold boot).
void recordFault(health::Fault fault) {
  faultlog::record(fault, timesync::now(), supply.valid ? supply.millivolts : 0);
}

// Puts the controller to sleep; a BUSY fault ends the wake with a backoff.
// Either way one bounded power-off (with a reset after a fault) has run, so
// the panel is no longer marked as left active.
void finishPanel(epd::Panel& panel) {
  const bool ok = panel.sleep();
  bus.end();
  health::panelIdle();
  if (!ok) {
    recordFault(health::Fault::PanelTimeout);
    faultSleep("EPD power-off timed out");
  }
}

// An earlier wake ended without powering the panel off: it may still be
// mid-refresh with its drive voltages on. Reset the controller and run its
// bounded power-off. What the glass shows is unknown afterwards, so the
// retained clock frame is dropped and the page is redrawn in full.
void recoverPanel(uint8_t model) {
  ESP_LOGW(TAG, "panel left active by the previous wake; powering it off");
  beginPanel(model);
  bus.setReset(false);
  bus.delayMs(10);
  bus.setReset(true);
  bus.delayMs(10);
  panelFor(model).sleep();
  if (model == kModel2in9d) panel2in9d.invalidateCache();
  bus.end();
  health::panelIdle();
  st().clockFrameReady = false;
  st().forceWeather = true;
}

// Full refresh of the canvas on the configured panel.
void showFrame(uint8_t model, bool confirmClock) {
  st().clockFrameReady = false;
  st().weatherDay = 0;  // showWeather sets it after its refresh
  epd::Panel& panel = panelFor(model);
  beginPanel(model);
  const int64_t started = esp_timer_get_time();
  panel.initFull();
  panel.displayFull(canvas.buffer());
  ESP_LOGI(TAG, "full refresh %s in %lldms", panel.timedOut() ? "TIMED OUT" : "done",
           (esp_timer_get_time() - started) / 1000);
  if (confirmClock && model == kModel2in9d) panel2in9d.confirmClockFrame();
  finishPanel(panel);
  if (!panel.timedOut()) {
    // Machine-readable completion for the local flasher; no credentials/IDs.
    printf("IP29_READY/1 display\n");
    fflush(stdout);
    health::clearBrownouts();  // the supply carried this wake's work
  }
  st().clockFrameReady = confirmClock && clockTrusted() && !panel.timedOut() &&
      (model != kModel2in9d || panel2in9d.hasClockFrame());
}

// Minute update. False when the 2.9D retained frame is missing and a full
// weather frame must be rebuilt first.
bool refreshClock(uint32_t now) {
  char digits[4];
  const uint32_t shown = displayTime(now);
  clockDigits(shown, digits);
  if (st().model == kModel2in9d) {
    using Refresh = epd::Epd2in9dPanel::ClockRefresh;
    const Refresh mode = panel2in9d.prepareClockFrame(canvas.buffer());
    if (mode == Refresh::Recover) return false;
    drawnClock = shown;
    // Weather/date/message pixels outside the clock area stay as retained.
    ui::clearClockArea(canvas);
    ui::drawClockDigits(canvas, digits);
    beginPanel(kModel2in9d);
    if (mode == Refresh::Full) {
      panel2in9d.initFull();
      panel2in9d.displayFull(canvas.buffer());
      panel2in9d.confirmClockFrame();
    } else {
      // Full-window differential update without the reference driver's fixed
      // source-voltage/VCOM overrides. Keep reset power settings for Board1.
      panel2in9d.initPartial(epd::Epd2in9dPanel::PartialDrive::ControllerDefault);
      panel2in9d.displayPartial(0, epd::kWidth - 1, 0, epd::kHeight - 1, canvas.buffer());
    }
    const bool ok = !panel2in9d.timedOut() && panel2in9d.hasClockFrame();
    ESP_LOGI(TAG, "[EPD CLOCK] %.4s %s %s", digits, mode == Refresh::Full ? "maintenance full" : "partial default-power",
             ok ? "complete" : "FAILED");
    if (panel2in9d.timedOut()) {
      panel2in9d.sleep();
      bus.end();
      health::panelIdle();
      recordFault(health::Fault::PanelTimeout);
      faultSleep("EPD clock refresh timed out");
    }
    finishPanel(panel2in9d);
    return ok;
  }
  // WX29 keeps its RAM in deep sleep: send only the clock window.
  drawnClock = shown;
  beginPanel(st().model);
  wx29.initPartial();
  canvas.clear();
  ui::drawClockDigits(canvas, digits);
  wx29.displayPartial(ui::kClockX0, ui::kClockX1, ui::kClockY0, ui::kClockY1, canvas.buffer());
  ESP_LOGI(TAG, "[EPD CLOCK] %.4s partial", digits);
  if (wx29.timedOut()) {
    wx29.sleep();
    bus.end();
    health::panelIdle();
    recordFault(health::Fault::PanelTimeout);
    faultSleep("EPD clock refresh timed out");
  }
  finishPanel(wx29);
  return true;
}

// ---------------------------------------------------------------- sleeping

// While the saved network is missing, the weather page tries it again at
// offline::State::retryAt (RTC-backed wall time, no NTP needed) and keeps its
// minute clock meanwhile, without the radio. Returns when the retry is due,
// or (`updateClock`) when the page must first be redrawn in full from what
// the device has: a new day, or a lost clock frame. `updateClock` also puts
// the current minute on the panel unless this wake already drew it.
void waitOfflineRetry(bool updateClock) {
  const uint32_t start = timesync::now();
  if (!offlineWaiting(start)) return;
  if (updateClock && (weatherDayStale(start) ||
                      (st().showTime == 1 && clockTrusted() && (!st().clockFrameReady || dRecoveryNeeded()))))
    return;
  if (updateClock && canUpdateClock() && !clockShown(start) && !refreshClock(start)) {
    st().clockFrameReady = false;
    return;
  }
  const auto now = timesync::now();
  if (offline::retryDue(st().offline, now)) return;
  sleepFor(offline::nextSleep(st().offline, now, canUpdateClock(), secondsToNextMinute(now)));
}

[[noreturn]] void sleepUntilNetworkRetry() {
  const uint32_t now = timesync::now();
  uint32_t seconds = networkWaitSeconds(now);
  if (dRecoveryNeeded()) {
    const uint32_t api = weatherWaitSeconds(now);
    if (seconds < api) seconds = api;
    sleepFor(seconds ? seconds : 60);
  }
  // With a trusted clock keep minute updates alive between retries.
  if (canUpdateClock()) sleepFor(secondsToNextMinute(now));
  sleepFor(seconds ? seconds : kWeatherOnlyWakeSeconds);
}

[[noreturn]] void sleepUntilNextWake() {
  if (st().setupRequired) sleepButtonOnly();
  if (weatherPage() && st().offline.mode != offline::Mode::Normal) {
    waitOfflineRetry(false);
    sleepFor(1);
  }
  if (st().network.failures) sleepUntilNetworkRetry();
  const uint32_t now = timesync::now();
  if (canUpdateClock()) sleepFor(secondsToNextMinute(now));
  uint32_t seconds = kWeatherOnlyWakeSeconds;
  if (clockTrusted()) {
    const int32_t untilDue = static_cast<int32_t>(st().nextWeather - now);
    // Sleep to the refresh itself, even when it is seconds away (the drift
    // correction ends a long sleep a little early); an overdue one that
    // could not run on this wake waits a minute.
    if (untilDue < static_cast<int32_t>(seconds)) seconds = untilDue <= 0 ? 60 : static_cast<uint32_t>(untilDue);
    // Outside the update hours nothing can run before the window opens: do
    // not wake every minute for an overdue interval (weather-only layout).
    const uint32_t opens = secondsUntilWindow(now);
    if (opens > seconds) seconds = opens < kWeatherOnlyWakeSeconds ? opens : kWeatherOnlyWakeSeconds;
  }
  sleepFor(seconds);
}

// ---------------------------------------------------------------- wakes

// Minute wake with the retained settings. Returns only when the weather path
// must run (weather due, or the clock frame has to be rebuilt).
void minuteWake() {
  trace::path("clock");
  RetainedState& s = st();
  const uint32_t now = timesync::now();
  const bool radio = !backoff::weatherBlocked(s.weather, s.weatherHash, true, now);
  const bool due = refreshDue(now);
  ESP_LOGI(TAG, "minute wake: due=%d window=%d radio=%d", due, windowOpen(now), radio);
  if (due && (!usesDClock() || radio)) return;
  // A new day, or a lost clock frame while the network is missing: the page
  // is redrawn in full from what the device has.
  const bool frameLost = dRecoveryNeeded() || (s.showTime == 1 && !s.clockFrameReady);
  if (weatherDayStale(now) || (frameLost && offlineWaiting(now))) return;
  if (frameLost) {
    const uint32_t wait = networkWaitSeconds(now) > weatherWaitSeconds(now) ? networkWaitSeconds(now)
                                                                             : weatherWaitSeconds(now);
    if (wait == 0) return;  // rebuild now, even outside the weather hours
    sleepFor(wait);
  }
  if (s.network.failures && !(s.showTime == 1)) sleepUntilNetworkRetry();
  if (s.showTime == 1 && !refreshClock(now)) {
    s.forceWeather = true;
    return;
  }
  sleepUntilNextWake();
}

uint8_t setupModel = kModel2in9d;
static_assert(portal::kJoinWindowMs == 5 * 60 * 1000, "ui::drawPortal says 5 minutes to join");
void showPortalScreen() {
  ui::drawPortal(canvas, wifi::hotspotName());
  showFrame(setupModel, false);
}

// Cell voltage, read at most once per wake and before Wi-Fi starts where
// possible (the radio's load lowers the cell reading).
bool supplySampled = false;
void sampleSupply() {
  if (supplySampled) return;
  supply = battery::sample();
  supplySampled = true;
  trace::millivolts(supply.valid ? supply.millivolts : 0);
}

// Low battery: nothing but a voltage check every few hours and on a press.
[[noreturn]] void lowBatterySleep() {
  trace::path("lowbat");
  bus.end();
  power::deepSleep(kLowBatteryCheckSeconds);
}

[[noreturn]] void enterLowBattery() {
  ESP_LOGW(TAG, "battery low (%u mV): stopped until it is charged", unsigned(supply.millivolts));
  health::setLowBattery(true);
  recordFault(health::Fault::LowBattery);
  st().clockFrameReady = false;
  ui::drawLowBattery(canvas);
  showFrame(st().settingsValid ? st().model : unconfiguredModel(), false);
  lowBatterySleep();
}

// Returns when the device may use the radio and the panel. Below the stop
// voltage, or after repeated brownout resets, it shows the notice once and
// from then on only checks the voltage; a reading that is not a cell voltage
// never stops it. `onlyIfStopped`: a cheap check for wakes that are not
// about to use the radio (the minute clock), which then do not sample.
// True when this call ended a low-battery stop.
bool supplyGate(bool onlyIfStopped, uint8_t brownouts = 0) {
  const bool stopped = health::lowBattery();
  if (!stopped && onlyIfStopped) return false;
  sampleSupply();
  if (stopped) {
    if (battery::tooLow(supply.valid, supply.millivolts, true)) lowBatterySleep();
    ESP_LOGW(TAG, "battery recovered (%u mV): resuming", unsigned(supply.millivolts));
    health::setLowBattery(false);
    health::clearBrownouts();
    st().forceWeather = true;
    st().clockFrameReady = false;
    return true;
  }
  if (battery::tooLow(supply.valid, supply.millivolts, false) || brownouts >= kBrownoutsBeforeStop)
    enterLowBattery();
  return false;
}
// "3987", or the verdict when there is no voltage ("clipped", "error").
const char* supplyMillivolts(char (&text)[8]) {
  if (!supply.millivolts) return battery::verdict(supply);
  snprintf(text, sizeof(text), "%u", unsigned(supply.millivolts));
  return text;
}

void drawSupplyIcon() {
  // Bars from the measured voltage, on USB too (no USB sense: the divider then
  // shows the charger's voltage). A reading that is not a cell voltage (ADC
  // error, clipped divider) draws no icon.
  sampleSupply();
  char bars[8] = "none", mv[8];
  if (supply.valid) {
    const uint8_t n = battery::bars(supply.millivolts, st().batteryShown);
    st().batteryShown = static_cast<uint8_t>(n + 1);
    ui::drawBatteryIcon(canvas, n);
    snprintf(bars, sizeof(bars), "%u", unsigned(n));
  }
  // Machine-readable for bench checks; no identifiers.
  printf("IP29_POWER/1 mv=%s bars=%s\n", supplyMillivolts(mv), bars);
  fflush(stdout);
}

// The weather just downloaded, kept for an instant redraw when a short press
// comes back to the weather page within the update interval.
void rememberWeather(const AppConfig& cfg, const WeatherData& weather) {
  snapshot::store(st().shown, weather, timesync::now(), cfg.weatherHash());
}

// Local day of a weather picture: its date, else the day it is drawn.
int32_t pictureDay(const WeatherData& weather) {
  int y = 0, m = 0, d = 0;
  if (weather.date.size() == 10 && sscanf(weather.date.c_str(), "%4d-%2d-%2d", &y, &m, &d) == 3 &&
      m >= 1 && m <= 12 && d >= 1 && d <= cal::daysInMonth(y, m))
    return cal::daysFromCivil(y, m, d);
  return localDay(timesync::now());
}

void showWeather(const AppConfig& cfg, const WeatherData& weather) {
  const bool withClock = cfg.showTime == 1 && clockTrusted();
  if (withClock) {
    drawnClock = displayTime(timesync::now());
    char digits[4]; clockDigits(drawnClock, digits);
    ui::drawWeatherWithClock(canvas, weather, digits);
  } else ui::drawWeatherOnly(canvas, weather);
  drawSupplyIcon();
  showFrame(cfg.epdModel, withClock);
  st().weatherDay = pictureDay(weather);
}

// Anniversary photo set on the phone (/fs/photo.bin), or nullptr.
const uint8_t* loadPhoto(const AppConfig& cfg) {
  static uint8_t photo[features::kPhotoBytes];
  if (!cfg.anniversary.photo) return nullptr;
  char path[32];
  snprintf(path, sizeof(path), "%s/%s", kFsRoot, features::kPhotoFile);
  FILE* f = fopen(path, "rb");
  if (!f) return nullptr;
  const bool ok = fread(photo, 1, sizeof(photo), f) == sizeof(photo);
  fclose(f);
  return ok ? photo : nullptr;
}

// Calendar, phone-set or custom page from the trusted clock. The calendar
// and phone-set pages redraw at local midnight; a custom page when its
// Refresh policy says.
void showLocal(const AppConfig& cfg) {
  const uint8_t page = st().page;
  const bool custom = kit::render(page, canvas, timesync::now(), cfg.epdType.c_str());
  if (!custom && !ui::drawFeaturePage(canvas, page, cfg, timesync::now(), loadPhoto(cfg)))
    ui::drawCalendar(canvas, cal::localDate(timesync::now()));
  drawSupplyIcon();
  showFrame(cfg.epdModel, false);
  st().forceWeather = false;
  st().nextWeather = custom ? kit::pageNextRefresh(page, timesync::now()) : cal::nextLocalMidnight(timesync::now()) + 5;
}

bool stockChartPage() { return st().page == static_cast<uint8_t>(Page::StockChart); }

// Identity of a kept stock picture: the page and its codes (pageHash) and
// this firmware, since another build may draw the same quotes differently.
uint32_t pictureHash(const AppConfig& c, uint8_t page) {
  char elf[9] = "";
  esp_app_get_elf_sha256(elf, sizeof(elf));
  uint32_t hash = pageHash(c, page);
  for (const char* p = elf; *p; ++p) hash = (hash ^ static_cast<uint8_t>(*p)) * 16777619u;
  return hash;
}

// Quotes for the current stock page over the connected station; the page is
// drawn by showStocks after Wi-Fi stops.
stock::Result fetchStocks(const AppConfig& cfg) {
  std::vector<std::string> codes = cfg.stocks;
  if (stockChartPage() && codes.size() > 1) codes.resize(1);
  return stock::fetch(codes, codes.size(), kStockBudgetMs, button::cancellation());
}

void showStocks(const AppConfig& cfg, const stock::Result& r) {
  const uint32_t now = timesync::now();
  if (stockChartPage()) ui::drawStockChart(canvas, r.quotes.front(), r.series.empty() ? stock::Series{} : r.series.front(), now);
  else ui::drawStockList(canvas, r.quotes, r.series, now);
  const uint32_t until = stock::nextRefresh(now, stock::marketClosedToday(r.quotes.front().stamp, now));
  // Kept without the battery icon (redrawn on use) for a press back to this
  // page before `until`; written after the refresh so it adds no delay.
  std::unique_ptr<uint8_t[]> picture(new (std::nothrow) uint8_t[epd::kFrameBytes]);
  if (picture) memcpy(picture.get(), canvas.buffer(), epd::kFrameBytes);
  drawSupplyIcon();
  showFrame(cfg.epdModel, false);
  st().forceWeather = false;
  st().nextWeather = until;
  const uint8_t page = st().page;
  if (!picture || !frame_cache::save(kFsRoot, page, pictureHash(cfg, page), now, until, picture.get(), epd::kFrameBytes))
    ESP_LOGW(TAG, "stock picture not kept");
}
bool fitsNews(void* context, const std::string& text) {
  const auto& cfg = *static_cast<const AppConfig*>(context);
  return ui::messageFits(canvas, cfg.showTime == 1 && clockTrusted(), text);
}
void updateNews(const AppConfig& cfg, WeatherData& weather) {
  if (!clockTrusted()) return;
  // A custom footer (main/custom/weather_footer.cpp) replaces the headline
  // and its request; text that does not fit keeps the headline.
  const std::string footer = kit::weatherFooter(timesync::now());
  if (!footer.empty()) {
    if (fitsNews(const_cast<AppConfig*>(&cfg), footer)) {
      weather.message = footer;
      return;
    }
    ESP_LOGW(TAG, "custom footer does not fit; keeping the headline");
  }
  news::Fits fits{fitsNews, const_cast<AppConfig*>(&cfg)};
  const auto result = news::fetch(st().news, timesync::now(), fits, button::cancellation());
  // Failure is independent of weather/backoff. Cancellation is handled by
  // the caller after its resources (including a committed portal) are closed.
  const auto message = news::message(st().news, timesync::now(), fits);
  if (!message.empty()) weather.message = message;
  ESP_LOGI(TAG, "news: result=%u cached=%u", static_cast<unsigned>(result), !message.empty());
}
// The last attempt to reach the network or this page's source failed (the
// backoff record is shared with the stock pages, keyed by the page hash).
bool unreachable() {
  const RetainedState& s = st();
  return s.offline.mode != offline::Mode::Normal || s.network.failures ||
         (s.weather.failureCount && s.weather.configHash == s.weatherHash);
}

// The weather page from what the device has, without a download: the last
// download as it was while it is current (same day, within the update
// interval), else its offline form (snapshot::offline). Its message line is
// the custom footer when there is one (local content); otherwise the
// headline: as downloaded or cached while current, empty when offline.
WeatherData localWeather(const AppConfig& cfg) {
  RetainedState& s = st();
  const uint32_t now = timesync::now();
  const std::string today = cal::isoDate(cal::localDate(now));
  WeatherData w;
  const bool current = snapshot::fresh(s.shown, now, cfg.weatherHash(), s.sleepMinutes, today) && snapshot::load(s.shown, w);
  if (!current) {
    const bool recent = now >= s.shown.fetchedAt && now - s.shown.fetchedAt < static_cast<uint32_t>(s.sleepMinutes) * 60U;
    w = snapshot::offline(s.shown, cfg.weatherHash(), cfg.city, today, recent);
  }
  const std::string footer = kit::weatherFooter(now);
  news::Fits fits{fitsNews, const_cast<AppConfig*>(&cfg)};
  if (!footer.empty() && fits(footer)) w.message = footer;
  else if (unreachable()) w.message.clear();
  else if (!current) w.message = news::message(s.news, now, fits);
  return w;
}

// No weather could be downloaded on this wake. The page is redrawn from what
// the device has only where the panel does not show it as it should: after a
// press onto it, with another picture on the panel, on a new day, or with
// the clock frame lost. True when it was redrawn.
bool showOfflineIfNeeded(const AppConfig& cfg) {
  if (!clockTrusted()) return false;
  const uint32_t now = timesync::now();
  const bool needed = navigated || !st().weatherDay || weatherDayStale(now) ||
                      (cfg.showTime == 1 && !st().clockFrameReady) || dRecoveryNeeded();
  if (!needed) return false;
  ESP_LOGI(TAG, "weather page drawn without a download");
  showWeather(cfg, localWeather(cfg));
  return true;
}

// NTP has just set the clock. One that was trusted before shows the rate it
// ran at since the previous sync, which is then taken off on every wake
// (clock_drift.h); an untrusted one only starts the measurement.
void ntpSynced(bool hadTime) {
  RetainedState& s = st();
  const uint32_t since = s.drift.anchorUnix ? timesync::now() - s.drift.anchorUnix : 0;
  const bool learned = hadTime && drift::learn(s.drift, timesync::lastStepUs(), timesync::now(), timesync::nowUs());
  if (!hadTime) drift::anchor(s.drift, timesync::now(), timesync::nowUs());
  if (hadTime)
    ESP_LOGI(TAG, "NTP: step %lld ms after %lu s, rate %ld ppm%s",
             static_cast<long long>(timesync::lastStepUs() / 1000), static_cast<unsigned long>(since),
             static_cast<long>(s.drift.ppm), learned ? " (learned)" : "");
  else
    ESP_LOGI(TAG, "NTP: clock set, rate measurement starts");
  s.timeValid = true;
  s.lastNtpSync = timesync::now();
}

// The clock was set from a response's HTTP Date (NTP failed).
void httpDateAdopted(uint32_t serverTime) {
  RetainedState& s = st();
  timesync::set(serverTime);
  drift::forget(s.drift, timesync::nowUs());
  s.timeValid = true;
  s.lastNtpSync = serverTime;
}

void completeSetup(const AppConfig& cfg, const WeatherData& weather) {
  adoptSettings(cfg);
  st().weather = WeatherBackoff{}; st().network = NetworkRetry{};
  st().offline = {};
  st().forceWeather = false; st().portalAttempted = false;
  st().setupRequired = false;
  st().nextWeather = timesync::now() + static_cast<uint32_t>(cfg.sleepMinutes) * 60;
  if (kit::kindOf(st().page) == kit::PageKind::Local) {
    wifi::stop();
    if (clockTrusted()) showLocal(cfg);
    else { st().forceWeather = true; st().nextWeather = timesync::now(); }
    return;
  }
  if (kit::kindOf(st().page) == kit::PageKind::Stock) {
    // The station is still up: show the first stock page right away.
    const auto quotes = fetchStocks(cfg);
    wifi::stop();
    if (quotes.ok && clockTrusted()) showStocks(cfg, quotes);
    else { st().forceWeather = true; st().nextWeather = timesync::now(); }  // retry on the next wake
    return;
  }
  WeatherData display = weather;
  updateNews(cfg, display);
  rememberWeather(cfg, display);
  // The portal HTTP server is already stopped and the settings committed.
  // Stop RF before refreshing so the existing EPD light-sleep path still runs.
  wifi::stop();
  showWeather(cfg, display);
}
bool setup(AppConfig& cfg, bool haveConfig) {
  const auto timeout = kPortalTimeoutMs;
  trace::path("portal");
  setupModel = haveConfig ? cfg.epdModel : unconfiguredModel();
  if (!haveConfig) {
    // A fresh setup page preselects the detected screen model.
    cfg.epdModel = setupModel;
    cfg.epdType = setupModel == kModel2in9d ? "epd2in9d" : "wx29";
  }
  button::take();  // consume the entry event, never its later release
  button::setContext(button::Context::Portal);
  armWakeBudget(timeout + kWakeBudgetMs);
  const auto result = portal::run(cfg, haveConfig, kFsRoot, timeout, completeSetup, showPortalScreen,
                                  button::cancellation());
  button::take();  // an exit press must not become a refresh/another portal
  button::setContext(button::Context::Updating);
  armWakeBudget(kWakeBudgetMs);
  return result == portal::Exit::Saved;
}

// Calendar and custom pages: no network unless the clock needs NTP (cold
// boot, or a day since the last sync). They work offline for as long as the
// clock runs; a failed sync with a trusted clock still redraws.
[[noreturn]] void calendarCycle(AppConfig& cfg, bool firstRun) {
  trace::path("local");
  RetainedState& s = st();
  const uint32_t now = timesync::now();
  // A trusted clock draws the page first, so a press shows it at once; the
  // daily time sync follows the refresh and redraws only if the day changed.
  if (clockTrusted()) {
    s.network = NetworkRetry{};
    const uint32_t drawnDay = cal::nextLocalMidnight(timesync::now());
    showLocal(cfg);
    // While the weather page knows the saved network is missing, the sync
    // waits for its next hourly try instead of scanning on every wake.
    const bool missing = s.offline.mode != offline::Mode::Normal && !offline::retryDue(s.offline, now);
    if (now - s.lastNtpSync >= kCalendarNtpSeconds && !missing) {
      const auto connection = wifi::connect(cfg.wifiSsid, cfg.wifiPassword, s.wifiHint, button::cancellation());
      yieldToSetup();
      if (connection.status == wifi::ConnectStatus::Cancelled) sleepFor(0);
      if (connection.connected()) s.offline = {};
      if (connection.connected() &&
          timesync::syncNtp(kNtpTimeoutMs, button::cancellation()) == operation::Result::Ok)
        ntpSynced(true);
      yieldToSetup();
      wifi::stop();
      if (cal::nextLocalMidnight(timesync::now()) != drawnDay) showLocal(cfg);
    }
    sleepUntilNextWake();
  }
  // No trusted clock (a cold boot): nothing can be drawn before a sync.
  sampleSupply();
  const auto connection = wifi::connect(cfg.wifiSsid, cfg.wifiPassword, s.wifiHint, button::cancellation());
  yieldToSetup();
  if (connection.status == wifi::ConnectStatus::Cancelled) sleepFor(0);
  if (connection.connected()) s.offline = {};
  if (connection.connected() &&
      timesync::syncNtp(kNtpTimeoutMs, button::cancellation()) == operation::Result::Ok)
    ntpSynced(false);
  yieldToSetup();
  wifi::stop();
  if (!clockTrusted()) {
    s.forceWeather = true;
    backoff::recordNetworkFailure(s.network, false, now);
    if (firstRun) {
      ui::drawWifiFailed(canvas);
      showFrame(cfg.epdModel, false);
    }
    sleepUntilNetworkRetry();
  }
  s.network = NetworkRetry{};
  showLocal(cfg);
  sleepUntilNextWake();
}

// Stock pages: quotes on the trading-session schedule with the weather path's
// connection and NTP / HTTP Date handling; backoff keyed by pageHash.
[[noreturn]] void stockCycle(AppConfig& cfg, bool firstRun, bool manualUpdate) {
  trace::path("stock");
  RetainedState& s = st();
  uint32_t now = timesync::now();
  // Pressed onto this page before its next refresh slot: the picture kept at
  // its last refresh is what a download would show now, so it is drawn at
  // once without the radio.
  uint32_t until = 0;
  if (navigated && clockTrusted() &&
      frame_cache::load(kFsRoot, s.page, pictureHash(cfg, s.page), now, canvas.buffer(), epd::kFrameBytes, until)) {
    ESP_LOGI(TAG, "stocks: kept picture until %u", static_cast<unsigned>(until));
    drawSupplyIcon();
    showFrame(cfg.epdModel, false);
    s.forceWeather = false;
    s.nextWeather = until;
    sleepUntilNextWake();
  }
  if (backoff::weatherBlocked(s.weather, s.weatherHash, clockTrusted(), now) && !manualUpdate) {
    ESP_LOGW(TAG, "Stock request deferred by backoff (class %u)", s.weather.failureClass);
    const uint32_t wait = weatherWaitSeconds(now);
    sleepFor(wait ? (wait > 3600 ? 3600 : wait) : 60);
  }
  sampleSupply();
  const auto connection = wifi::connect(cfg.wifiSsid, cfg.wifiPassword, s.wifiHint, button::cancellation());
  yieldToSetup();
  if (connection.status == wifi::ConnectStatus::Cancelled) sleepFor(0);
  if (!connection.connected()) {
    wifi::stop();
    s.forceWeather = true;
    backoff::recordNetworkFailure(s.network, clockTrusted(), timesync::now());
    // A press onto this page must not leave the previous page on the panel.
    if (firstRun && !clockTrusted()) ui::drawWifiFailed(canvas);
    else if (firstRun || navigated) ui::drawStockFailed(canvas);
    if (firstRun || navigated) showFrame(cfg.epdModel, false);
    sleepUntilNetworkRetry();
  }
  const bool hadTime = clockTrusted();
  const bool ntpWanted = !hadTime || now - s.lastNtpSync >= kNtpIntervalSeconds;
  const bool ntpOk = ntpWanted && timesync::syncNtp(kNtpTimeoutMs, button::cancellation()) == operation::Result::Ok;
  yieldToSetup();
  if (ntpOk) ntpSynced(hadTime);
  const stock::Result result = fetchStocks(cfg);
  yieldToSetup();
  if (result.cancelled) sleepFor(0);
  if (result.ok && result.serverTime && ntpWanted && !ntpOk) httpDateAdopted(result.serverTime);
  wifi::stop();
  now = timesync::now();
  if (!clockTrusted()) {
    s.forceWeather = true;
    backoff::recordNetworkFailure(s.network, false, now);
    if (firstRun) {
      ui::drawWifiFailed(canvas);
      showFrame(cfg.epdModel, false);
    }
    sleepUntilNetworkRetry();
  }
  s.network = NetworkRetry{};
  s.offline = {};
  backoff::recordWeather(s.weather, result.ok ? weather::Failure::None : result.failure, 0, s.weatherHash,
                        kStockBackoffMinutes, now);
  ESP_LOGI(TAG, "stocks: ok=%d quotes=%u", result.ok, unsigned(result.quotes.size()));
  if (result.ok) {
    showStocks(cfg, result);
  } else {
    s.forceWeather = false;
    s.nextWeather = stock::nextRefresh(now, false);
    // Keep the previous picture; a fresh start or a press shows the error.
    if (firstRun || manualUpdate) {
      ui::drawStockFailed(canvas);
      showFrame(cfg.epdModel, false);
    }
  }
  sleepUntilNextWake();
}

[[noreturn]] void weatherCycle(AppConfig& cfg, bool firstRun, bool manualUpdate = false) {
  button::setContext(button::Context::Updating);
  yieldToSetup();
  trace::path("weather");
  const kit::PageKind kind = kit::kindOf(st().page);
  if (kind == kit::PageKind::Local) calendarCycle(cfg, firstRun);
  if (kind == kit::PageKind::Stock) stockCycle(cfg, firstRun, manualUpdate);
  RetainedState& s = st();
  // Pressed back to the weather page within the update interval: the last
  // download is still current, so it is shown right away without the radio
  // (localWeather: as downloaded, the headline left out when offline).
  if (navigated && clockTrusted() &&
      snapshot::fresh(s.shown, timesync::now(), cfg.weatherHash(), s.sleepMinutes, cal::isoDate(cal::localDate(timesync::now())))) {
    showWeather(cfg, localWeather(cfg));
    s.forceWeather = false;
    s.nextWeather = s.shown.fetchedAt + static_cast<uint32_t>(s.sleepMinutes) * 60U;
    sleepUntilNextWake();
  }
  uint32_t now = timesync::now();

  // Nothing to download on this wake: a new day, a lost clock frame or a
  // press onto this page while the saved network is missing is drawn from
  // what the device has, without the radio. With a single page a press
  // still retries the network at once.
  if (!firstRun && clockTrusted()) {
    const bool local = offlineWaiting(now) ? navigated || !manualUpdate
                                           : !manualUpdate && !refreshDue(now) && weatherDayStale(now);
    if (local) {
      showOfflineIfNeeded(cfg);
      sleepUntilNextWake();
    }
  }

  const bool blocked = backoff::weatherBlocked(s.weather, s.weatherHash, clockTrusted(), now);
  const bool rateLimited = s.weather.failureClass == static_cast<uint8_t>(weather::Failure::RateLimited);
  if (blocked && !offline::retryDue(s.offline, now) && (rateLimited || !manualUpdate)) {
    if (firstRun) {
      ui::drawWeatherFailed(canvas);
      showFrame(cfg.epdModel, false);
    } else if (showOfflineIfNeeded(cfg)) {
      sleepUntilNextWake();
    }
    ESP_LOGW(TAG, "Weather request deferred by backoff (class %u)", s.weather.failureClass);
    if (canUpdateClock()) {
      if (!refreshClock(now)) s.forceWeather = true;
      sleepFor(secondsToNextMinute(now));
    }
    const uint32_t wait = weatherWaitSeconds(now);
    sleepFor(wait ? (wait > 3600 ? 3600 : wait) : 60);
  }

  sampleSupply();
  ESP_LOGI(TAG, "Wi-Fi connect (SSID %u bytes)", unsigned(cfg.wifiSsid.size()));
  const auto connection = wifi::connect(cfg.wifiSsid, cfg.wifiPassword, s.wifiHint, button::cancellation());
  yieldToSetup();
  if (connection.status == wifi::ConnectStatus::Cancelled) sleepFor(0);
  offline::recordAutomatic(s.offline, connection.status, timesync::now());
  // The hourly retry of a missing network waits for the weather hours.
  if (s.offline.mode == offline::Mode::Away) s.offline.retryAt += secondsUntilWindow(s.offline.retryAt);
  if (!connection.connected()) {
    wifi::stop();
    s.forceWeather = true;
    const bool missing = s.offline.mode != offline::Mode::Normal;
    if (missing) s.network = {};
    else backoff::recordNetworkFailure(s.network, clockTrusted(), timesync::now());
    // The clock keeps running offline; only a start without any time says so.
    if (!showOfflineIfNeeded(cfg) && firstRun) {
      ui::drawWifiFailed(canvas);
      showFrame(cfg.epdModel, false);
    }
    if (missing) {
      // A wake that started on the retry itself has not drawn this minute.
      waitOfflineRetry(true);
      sleepFor(1);
    }
    sleepUntilNetworkRetry();
  }
  // A due missing-SSID retry may probe Wi-Fi during an API rate limit, but
  // must not fetch weather. Connection success clears the offline deadline,
  // preventing an expired retry from clamping every sleep to zero.
  if (blocked && rateLimited) {
    wifi::stop();
    if (showOfflineIfNeeded(cfg)) sleepUntilNextWake();
    sleepFor(canUpdateClock() ? secondsToNextMinute(timesync::now()) : weatherWaitSeconds(timesync::now()));
  }
  const bool hadTime = clockTrusted();
  const bool ntpWanted = !hadTime || now - s.lastNtpSync >= kNtpIntervalSeconds;
  const bool ntpOk = ntpWanted && timesync::syncNtp(kNtpTimeoutMs, button::cancellation()) == operation::Result::Ok;
  yieldToSetup();
  if (ntpOk) ntpSynced(hadTime);
  now = timesync::now();

  // TLS does not check certificate dates (MBEDTLS_HAVE_TIME_DATE is off), so
  // a cold boot whose NTP failed still fetches and adopts the HTTP Date below.
  // Without any trusted time the response is not shown or scheduled.
  weather::Result result = weather::fetch(cfg, now, 22000, button::cancellation());
  yieldToSetup();
  if (result.cancelled) sleepFor(0);
  if (clockTrusted()) {
    s.forceWeather = false;
    s.nextWeather = now + static_cast<uint32_t>(s.sleepMinutes) * 60U;
  }
  if (result.ok) {
    // Apply the weather response clock before the extra news request, so its
    // elapsed time is not lost by setting an older HTTP Date after downloading.
    if (result.serverTime && ntpWanted && !ntpOk) {
      httpDateAdopted(result.serverTime); now = result.serverTime;
      if (!hadTime) { s.forceWeather = false; s.nextWeather = now + static_cast<uint32_t>(s.sleepMinutes) * 60U; }
    }
  }
  if (!clockTrusted()) {
    result.ok = false;
    backoff::recordNetworkFailure(s.network, false, now);
  }
  if (result.ok) {
    updateNews(cfg, result.data);
    yieldToSetup();
  }
  wifi::stop();

  if (result.needsLocation && !s.portalAttempted) {
    s.portalAttempted = true;
    if (setup(cfg, true)) sleepUntilNextWake();
    firstRun = true;  // replace the now-closed portal with the weather error
  }
  if (clockTrusted()) {
    if (result.ok) {
      const bool changed = cfg.legacyLocation || cfg.locationId != result.location.id || cfg.locationName != result.location.name;
      cfg.locationId = result.location.id; cfg.locationName = result.location.name;
      cfg.city = result.data.city; cfg.legacyLocation = false;
      if (changed && !config::save(kFsRoot, cfg)) ESP_LOGW(TAG, "resolved location not persisted");
      adoptSettings(cfg); s.portalAttempted = false;
    }
    backoff::recordWeather(s.weather, result.ok ? weather::Failure::None : result.failure,
                          result.retryAfter, s.weatherHash, s.sleepMinutes, now);
  }

  if (result.ok) {
    ESP_LOGI(TAG, "weather: city=%s now=%s %s°C lunar=%s air=%s(%s) message=%s", result.data.city.c_str(),
             result.data.nowText.c_str(), result.data.nowTemp.c_str(), result.data.lunar.c_str(),
             result.data.airQuality.c_str(), result.data.aqi.c_str(), result.data.message.c_str());
    rememberWeather(cfg, result.data);
    showWeather(cfg, result.data);
    if (!usesDClock() || panel2in9d.hasClockFrame()) s.network = NetworkRetry{};
  } else {
    // A failed fetch with a lost 2.9D clock frame retries on the network
    // schedule (1/2/10/60 min); a missing clock was already recorded above.
    if (usesDClock() && clockTrusted()) backoff::recordNetworkFailure(s.network, true, now);
    // Only a fresh start shows the error page. Otherwise the previous
    // picture stays, unless the panel does not show this page as it should.
    if (firstRun) {
      ui::drawWeatherFailed(canvas);
      showFrame(cfg.epdModel, false);
    } else {
      showOfflineIfNeeded(cfg);
    }
  }
  sleepUntilNextWake();
}

}  // namespace

#if CONFIG_WEATHER_FAULT_INJECT
// Bench builds only (tools/build.ps1 refuses them as a release). Provokes one
// fault on the first timer wake after flashing, to prove the recovery paths
// on the real board; each kind fires once (remembered in NVS).
void stuckTimerTask(void*) {
  for (;;) {}
}
void injectFault(bool timerWake) {
  if (!timerWake || !faultlog::injectOnce(CONFIG_WEATHER_FAULT_INJECT)) return;
  printf("IP29_INJECT/1 kind=%d\n", CONFIG_WEATHER_FAULT_INJECT);
  fflush(stdout);
  const uint8_t model = st().settingsValid ? st().model : unconfiguredModel();
  switch (CONFIG_WEATHER_FAULT_INJECT) {
    case 1:  // the main task never finishes: the wake watchdog has to end it
      for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    case 2: {  // the timer task is stuck as well: only the RTC watchdog is left
      const esp_timer_create_args_t args = {.callback = stuckTimerTask, .arg = nullptr,
                                            .dispatch_method = ESP_TIMER_TASK, .name = "inject",
                                            .skip_unhandled_events = true};
      esp_timer_handle_t timer = nullptr;
      esp_timer_create(&args, &timer);
      esp_timer_start_once(timer, 1000);
      for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    case 3:
      abort();
    case 4:  // crash with the panel powered and mid-session
      beginPanel(model);
      panelFor(model).initFull();
      abort();
    case 5:
      sampleSupply();
      enterLowBattery();
    default:
      break;
  }
}
#endif

extern "C" void app_main() {
#if CONFIG_WEATHER_DIAGNOSTICS
  esp_log_level_set(TAG, ESP_LOG_INFO);
#endif
  detectedModel = -1;
  factoryActivated = false;
  supplySampled = false;
  navigated = false;
  drawnClock = 0;
  power::begin();
  timesync::applyTimezone();
  const power::Wake wake = power::wakeReason();
  const bool retainedValid = retained::load(wake == power::Wake::DeepSleep);
  // The RC slow clock gained time while asleep: take off the learned rate.
  if (retainedValid && clockTrusted()) timesync::shiftUs(-drift::correctionUs(st().drift, timesync::nowUs()));
  health::begin(wake == power::Wake::PowerOn);
  // Left by the wake watchdog one second ago (see power::armWatchdog).
  const health::Fault pending = health::takePending();
  RetainedState& s = st();
  if (!retainedValid) s.page = kPageCount;  // a fresh start shows the first configured page
  ESP_LOGI(TAG, "boot: reset=%s retained=%d settings=%d clock=%d", power::resetReasonName(), retainedValid,
           s.settingsValid, clockTrusted());

  const bool releaseWake = s.button.waitingForRelease;
  const int64_t previousDeadline = s.button.timerDeadlineUs;
  button::begin(power::buttonWake(), s.button);
  s.button.pending = button::Event::None;
  armWakeBudget(kWakeBudgetMs);
  const button::Event event = button::settle();
  // Further short presses made during the previous update (several pages).
  const uint8_t extraPresses = button::takeQueued();
  const bool pressed = event != button::Event::None;
  const bool explicitSetup = event == button::Event::Long;
  const bool manualUpdate = event == button::Event::Short;
  trace::cause(wake == power::Wake::PowerOn ? "cold" : wake == power::Wake::Abnormal ? "abnormal" :
               wake == power::Wake::Brownout ? "brownout" : pressed ? "button" : "timer");

  // Every cold boot (power-on, reset, the boot after flashing) checks the
  // battery divider once, so the production flasher can reject a board whose
  // ADC reads clipped or nothing. Deep-sleep wakes skip it.
  if (wake != power::Wake::DeepSleep) {
    sampleSupply();
    char mv[8];
    printf("IP29_BATTERY/1 status=%s mv=%s\n", battery::verdict(supply), supplyMillivolts(mv));
    printIdentity();
    faultlog::print();
  }
  // A custom page (or footer) whose drawing did not finish last time is
  // skipped from now on, until a different main/custom is flashed.
  if (const char* faulted = kit::checkGuard(wake == power::Wake::PowerOn)) {
    printf("IP29_CUSTOM_FAULT/1 page=%s\n", faulted);
    fflush(stdout);
  }

  // A release wake only rearms the input. Preserve the original timer's
  // absolute deadline; simultaneous timer/GPIO wakes still run due work.
  if (releaseWake && !pressed && !power::timerWake()) {
    if (!previousDeadline) sleepButtonOnly();
    if (previousDeadline > power::clockUs()) power::deepSleepUntil(previousDeadline);
  }
  // Clean up after a wake that did not end normally, before any sleep: the
  // panel first, then a record that can be read later over USB.
  uint8_t activeModel = 0;
  if (health::panelLeftActive(activeModel)) recoverPanel(activeModel);
  uint8_t brownouts = 0;
  if (pending != health::Fault::None) {
    recordFault(pending);
  } else if (wake == power::Wake::Abnormal) {
    ESP_LOGW(TAG, "abnormal reset: %s", power::resetReasonName());
    recordFault(power::resetWasWatchdog() ? health::Fault::Watchdog : health::Fault::Panic);
  } else if (wake == power::Wake::Brownout) {
    brownouts = health::noteBrownout();
    ESP_LOGW(TAG, "brownout reset (%u in a row)", unsigned(brownouts));
    recordFault(health::Fault::Brownout);
  }
#if CONFIG_WEATHER_FAULT_INJECT
  injectFault(wake == power::Wake::DeepSleep && !pressed && pending == health::Fault::None);
#endif
  if (pending == health::Fault::WakeTimeout && !pressed) faultSleep("wake budget exceeded");
  if (wake == power::Wake::Abnormal && !pressed) faultSleep("abnormal reset");
  // While stopped for low battery every wake only checks the voltage. After
  // a brownout the voltage decides too, before anything draws current again.
  const bool resumed = supplyGate(wake != power::Wake::Brownout, brownouts);
  if (wake == power::Wake::Brownout && !pressed) faultSleep("brownout reset");
  if (s.setupRequired && !pressed) sleepButtonOnly();

  if (!pressed) waitOfflineRetry(true);
  if (!pressed && !offlineRetryDue(timesync::now()) &&
      retainedValid && s.settingsValid && clockTrusted()) minuteWake();

  // Everything from here on uses the radio or a full refresh.
  supplyGate(false);

  // Weather, recovery or portal: needs the filesystem and configuration.
  const bool fsOk = mountFilesystem();
  if (!fsOk) {
    s.offline = {};  // filesystem faults do not count as an absent saved SSID
    // Say so once on the panel (built-in glyphs need no font file) instead
    // of retrying every hour with nothing to see.
    if (!s.storageNoticeShown) {
      recordFault(health::Fault::Filesystem);
      ui::drawStorageFault(canvas);
      showFrame(s.settingsValid ? s.model : unconfiguredModel(), false);
      s.storageNoticeShown = true;
    }
    faultSleep("filesystem unavailable");  // never format or discard credentials
  }
  s.storageNoticeShown = false;
  AppConfig cfg;
  if (factory::run(kFsRoot, factoryHooks, pressed)) factorySleep();
  // Factory resource validation uses a short watchdog; restore the normal
  // dispatcher budget after successful first-use activation.
  armWakeBudget(kWakeBudgetMs);
  bool haveConfig = fsOk && config::load(kFsRoot, cfg);
  if (haveConfig) {
    ESP_LOGI(TAG, "config: model=%s showtime=%u interval=%umin hours=%u-%u city=%s ssid=%u bytes", cfg.epdType.c_str(),
             cfg.showTime, cfg.sleepMinutes, cfg.startHour, cfg.endHour, cfg.city.c_str(),
             unsigned(cfg.wifiSsid.size()));
    adoptSettings(cfg);
    if (wake != power::Wake::DeepSleep) printConfigIdentity(&cfg);
    // A short press shows the next page (a single page just refreshes). The
    // press that ends a low-battery stop is the "press the key" of that
    // notice: it brings back the page that was showing, without moving on.
    if (manualUpdate && !resumed && !s.setupRequired)
      advancePage(cfg, 1u + extraPresses);
  } else {
    ESP_LOGW(TAG, "no valid /config.json");
    if (wake != power::Wake::DeepSleep) printConfigIdentity(nullptr);
  }
  bool firstRun = !retainedValid;

  if (explicitSetup || s.setupRequired || !haveConfig || !cfg.weatherReady()) {
    if (setup(cfg, haveConfig)) sleepUntilNextWake();
    // The first press on the label page opened this setup and nothing was
    // saved (a press in the box, no phone, or given up): back to the label
    // page and its IO0-only sleep, exactly as shipped.
    if (factoryActivated && factory::rearm(kFsRoot)) {
      factoryEvent("REARMED", "setup-unfinished");
      factory::run(kFsRoot, factoryHooks);
      factorySleep();
    }
    if (!haveConfig || !cfg.weatherReady()) {
      s.portalAttempted = true;
      s.setupRequired = true;
      ui::drawPortalEnded(canvas);
      showFrame(haveConfig ? cfg.epdModel : unconfiguredModel(), false);
      sleepButtonOnly();
    }
    firstRun = true;
    s.forceWeather = true;
    s.offline = {};
    armWakeBudget(kWakeBudgetMs);
  }
  weatherCycle(cfg, firstRun, manualUpdate || explicitSetup);
}
