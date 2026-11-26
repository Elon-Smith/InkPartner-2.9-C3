// Weather station e-paper firmware: wake -> (clock | weather | portal) -> deep sleep.
//
// Every wake is one pass through app_main and ends in deep sleep:
//  * Minute wake (clock shown, time trusted, nothing due): redraw the clock
//    only, using the RTC-retained settings - no filesystem, no radio.
//  * Weather wake (interval due / cold boot / clock frame lost): mount the
//    filesystem, load /config.json, connect, fetch weather.com.cn, full refresh.
//  * Portal (three-second hold, or no usable configuration): open access
//    point and settings page for ten minutes.
// The configured pages (weather, calendar, stock chart, stock list) take
// turns on a short press. Only the weather page has the minute clock; the
// calendar redraws at midnight and the stock pages in trading sessions, all
// through the same due time (nextWeather) and full-refresh path.
#include "sdkconfig.h"
#if CONFIG_WEATHER_DIAGNOSTICS
#define LOG_LOCAL_LEVEL ESP_LOG_INFO
#endif
#include <cstdio>
#include <cstring>

#include "board/battery.h"
#include "board/battery_level.h"
#include "board/board.h"
#include "board/button.h"
#include "board/power.h"
#include "board/retained.h"
#include "calendar/cn_calendar.h"
#include "config/app_config.h"
#include "epd/canvas.h"
#include "epd/panel.h"
#include "epd/spi_bus.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net/http_date.h"
#include "net/https.h"
#include "net/time_sync.h"
#include "net/wifi.h"
#include "news/news.h"
#include "portal/portal.h"
#include "sdkconfig.h"
#include "stock/stock.h"
#include "ui/layout.h"
#include "ui/pages.h"
#include "ui/power_screens.h"
#include "factory/shipping.h"
#include "factory/generated.h"
#include "weather/backoff.h"
#include "weather/weather.h"

namespace {

const char* const TAG = "app";
constexpr const char* kFsRoot = "/fs";
constexpr uint32_t kWakeBudgetMs = 75000;
constexpr uint32_t kPortalTimeoutMs = 10 * 60 * 1000;
constexpr uint32_t kRecoveryPortalTimeoutMs = 5 * 60 * 1000;
constexpr uint32_t kFaultSleepSeconds = 3600;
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

bool pageEnabled(const AppConfig& c, uint8_t page) {
  for (uint8_t p : c.pages) if (p == page) return true;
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
  if (!pageEnabled(c, s.page)) s.page = c.pages.empty() ? static_cast<uint8_t>(Page::Weather) : c.pages.front();
  s.model = c.epdModel;
  // The minute clock belongs to the weather page only.
  s.showTime = weatherPage() ? c.showTime : 0;
  s.startHour = c.startHour;
  s.endHour = c.endHour;
  s.sleepMinutes = c.sleepMinutes;
  s.weatherHash = pageHash(c, s.page);
}

// Short press: the next configured page, refreshed right away.
void advancePage(const AppConfig& c) {
  if (c.pages.size() < 2) return;
  size_t i = 0;
  while (i < c.pages.size() && c.pages[i] != st().page) ++i;
  st().page = c.pages[(i + 1) % c.pages.size()];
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
  ESP_ERROR_CHECK(bus.begin(hz));
  // The MCU light-sleeps through the 2.9D's BUSY waits and long delays
  // instead of polling at 160 MHz (Watchy/GxEPD2 busy-callback strategy).
  // Never while Wi-Fi runs: the portal draws its page with the AP up. WX29
  // keeps its original waits.
  const bool sleepWaits = kEpdLightSleep && model == kModel2in9d && !wifi::running();
  bus.setIdleHook(sleepWaits ? power::lightSleep : nullptr);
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
  return refreshed && off && !panel.timedOut();
}

[[noreturn]] void sleepButtonOnly() {
  st().clockFrameReady = false;
  wifi::stop();
  bus.end();
  power::deepSleepButton();
}

[[noreturn]] void sleepFor(uint32_t seconds) {
  if (st().setupRequired || st().offline.mode == offline::Mode::ButtonSleep) sleepButtonOnly();
  if (st().offline.mode == offline::Mode::RetryPending) {
    const auto left = offline::remaining(st().offline, timesync::now());
    if (seconds > left) seconds = left;
  }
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

void wakeTimeout() { st().forceWeather = true; sleepFor(kFaultSleepSeconds); }
void armWakeBudget(uint32_t ms) { power::armWatchdog(ms, wakeTimeout); }

[[noreturn]] void faultSleep(const char* reason) {
  ESP_LOGE(TAG, "%s; safe sleep", reason);
  st().forceWeather = true;
  sleepFor(kFaultSleepSeconds);
}

// Puts the controller to sleep; a BUSY fault ends the wake with a backoff.
void finishPanel(epd::Panel& panel) {
  const bool ok = panel.sleep();
  bus.end();
  if (!ok) faultSleep("EPD power-off timed out");
}

// Full refresh of the canvas on the configured panel.
void showFrame(uint8_t model, bool confirmClock) {
  st().clockFrameReady = false;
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
  }
  st().clockFrameReady = confirmClock && clockTrusted() && !panel.timedOut() &&
      (model != kModel2in9d || panel2in9d.hasClockFrame());
}

[[noreturn]] void enterDormant() {
  st().offline.mode = offline::Mode::ButtonSleep;
  wifi::stop();
  ui::drawSleeping(canvas);
  showFrame(st().settingsValid ? st().model : unconfiguredModel(), false);
  sleepButtonOnly();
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
    faultSleep("EPD clock refresh timed out");
  }
  finishPanel(wx29);
  return true;
}

// ---------------------------------------------------------------- sleeping

// This deadline uses RTC-backed uptime/wall time without requiring NTP. It is
// checked before weather-hour/backoff gating. No radio work before it expires.
void waitOfflineRetry(bool updateClock) {
  if (st().offline.mode != offline::Mode::RetryPending || offline::retryDue(st().offline, timesync::now())) return;
  if (updateClock && canUpdateClock() && !refreshClock(timesync::now())) st().clockFrameReady = false;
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
  if (st().setupRequired || st().offline.mode == offline::Mode::ButtonSleep) sleepButtonOnly();
  if (st().offline.mode == offline::Mode::RetryPending) {
    waitOfflineRetry(false);
    sleepFor(1);
  }
  if (st().network.failures) sleepUntilNetworkRetry();
  const uint32_t now = timesync::now();
  if (canUpdateClock()) sleepFor(secondsToNextMinute(now));
  uint32_t seconds = kWeatherOnlyWakeSeconds;
  if (clockTrusted()) {
    const int32_t untilDue = static_cast<int32_t>(st().nextWeather - now);
    if (untilDue < static_cast<int32_t>(seconds)) seconds = untilDue < 60 ? 60 : static_cast<uint32_t>(untilDue);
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
  RetainedState& s = st();
  const uint32_t now = timesync::now();
  const bool radio = !backoff::weatherBlocked(s.weather, s.weatherHash, true, now);
  const bool due = s.forceWeather || (s.network.failures ? static_cast<int32_t>(now - s.network.dueUnix) >= 0
                                                         : static_cast<int32_t>(now - s.nextWeather) >= 0);
  ESP_LOGI(TAG, "minute wake: due=%d window=%d radio=%d", due, windowOpen(now), radio);
  if (due && windowOpen(now) && (!usesDClock() || radio)) return;
  if (dRecoveryNeeded() || (s.showTime == 1 && !s.clockFrameReady)) {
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
bool recoverySetup = false;
void showPortalScreen() {
  ui::drawPortal(canvas, wifi::hotspotName());
  if (recoverySetup) {
    // Keep the QR and URL from the new portal, changing only its phase/title.
    for (int x = 8; x < 20; ++x) for (int y = 122; y < epd::kHeight; ++y)
      canvas.buffer()[y * 16 + x / 8] |= 0x80 >> (x % 8);
    for (int x = 112; x < 124; ++x) for (int y = 122; y < epd::kHeight; ++y)
      canvas.buffer()[y * 16 + x / 8] |= 0x80 >> (x % 8);
    canvas.drawText(8, 122, "连接失败，请重新配网");
    canvas.drawText(112, 122, "5分钟内完成，短按退出");
  }
  showFrame(setupModel, false);
}

// Cell voltage, read at most once per wake and before Wi-Fi starts where
// possible (the radio's load lowers the cell reading).
battery::Reading supply;
bool supplySampled = false;
void sampleSupply() {
  if (supplySampled) return;
  supply = battery::sample();
  supplySampled = true;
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

void showWeather(const AppConfig& cfg, const WeatherData& weather) {
  const bool withClock = cfg.showTime == 1 && clockTrusted();
  if (withClock) {
    drawnClock = displayTime(timesync::now());
    char digits[4]; clockDigits(drawnClock, digits);
    ui::drawWeatherWithClock(canvas, weather, digits);
  } else ui::drawWeatherOnly(canvas, weather);
  drawSupplyIcon();
  showFrame(cfg.epdModel, withClock);
}

// Calendar page from the trusted clock; the next refresh is local midnight.
void showCalendar(const AppConfig& cfg) {
  ui::drawCalendar(canvas, cal::localDate(timesync::now()));
  drawSupplyIcon();
  showFrame(cfg.epdModel, false);
  st().forceWeather = false;
  st().nextWeather = cal::nextLocalMidnight(timesync::now()) + 5;
}

bool stockChartPage() { return st().page == static_cast<uint8_t>(Page::StockChart); }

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
  drawSupplyIcon();
  showFrame(cfg.epdModel, false);
  st().forceWeather = false;
  st().nextWeather = stock::nextRefresh(now, stock::marketClosedToday(r.quotes.front().stamp, now));
}
bool fitsNews(void* context, const std::string& text) {
  const auto& cfg = *static_cast<const AppConfig*>(context);
  return ui::messageFits(canvas, cfg.showTime == 1 && clockTrusted(), text);
}
void updateNews(const AppConfig& cfg, WeatherData& weather) {
  if (!clockTrusted()) return;
  news::Fits fits{fitsNews, const_cast<AppConfig*>(&cfg)};
  const auto result = news::fetch(st().news, timesync::now(), fits, button::cancellation());
  // Failure is independent of weather/backoff. Cancellation is handled by
  // the caller after its resources (including a committed portal) are closed.
  const auto message = news::message(st().news, timesync::now(), fits);
  if (!message.empty()) weather.message = message;
  ESP_LOGI(TAG, "news: result=%u cached=%u", static_cast<unsigned>(result), !message.empty());
}
void completeSetup(const AppConfig& cfg, const WeatherData& weather) {
  adoptSettings(cfg);
  st().weather = WeatherBackoff{}; st().network = NetworkRetry{};
  st().offline = {};
  st().forceWeather = false; st().portalAttempted = false;
  st().setupRequired = false;
  st().nextWeather = timesync::now() + static_cast<uint32_t>(cfg.sleepMinutes) * 60;
  if (st().page == static_cast<uint8_t>(Page::Calendar)) {
    wifi::stop();
    if (clockTrusted()) showCalendar(cfg);
    else { st().forceWeather = true; st().nextWeather = timesync::now(); }
    return;
  }
  if (!weatherPage()) {
    // The station is still up: show the first stock page right away.
    const auto quotes = fetchStocks(cfg);
    wifi::stop();
    if (quotes.ok && clockTrusted()) showStocks(cfg, quotes);
    else { st().forceWeather = true; st().nextWeather = timesync::now(); }  // retry on the next wake
    return;
  }
  WeatherData display = weather;
  updateNews(cfg, display);
  // The portal HTTP server is already stopped and the settings committed.
  // Stop RF before refreshing so the existing EPD light-sleep path still runs.
  wifi::stop();
  showWeather(cfg, display);
}
bool setup(AppConfig& cfg, bool haveConfig, bool recovery = false) {
  const auto timeout = recovery ? kRecoveryPortalTimeoutMs : kPortalTimeoutMs;
  recoverySetup = recovery;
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

// Calendar page: no network unless the clock needs NTP (cold boot, or a day
// since the last sync). A failed sync with a trusted clock still redraws.
[[noreturn]] void calendarCycle(AppConfig& cfg, bool firstRun, bool alreadyConnected) {
  RetainedState& s = st();
  const uint32_t now = timesync::now();
  if (alreadyConnected || !clockTrusted() || now - s.lastNtpSync >= kCalendarNtpSeconds) {
    if (!alreadyConnected) sampleSupply();
    const auto connection = alreadyConnected ? wifi::ConnectResult{wifi::ConnectStatus::Connected} :
        wifi::connect(cfg.wifiSsid, cfg.wifiPassword, s.wifiHint, button::cancellation());
    yieldToSetup();
    if (connection.status == wifi::ConnectStatus::Cancelled) sleepFor(0);
    if (connection.connected() &&
        timesync::syncNtp(kNtpTimeoutMs, button::cancellation()) == operation::Result::Ok) {
      s.timeValid = true;
      s.lastNtpSync = timesync::now();
    }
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
  }
  s.network = NetworkRetry{};
  s.offline = {};
  showCalendar(cfg);
  sleepUntilNextWake();
}

// Stock pages: quotes on the trading-session schedule with the weather path's
// connection and NTP / HTTP Date handling; backoff keyed by pageHash.
[[noreturn]] void stockCycle(AppConfig& cfg, bool firstRun, bool alreadyConnected, bool manualUpdate) {
  RetainedState& s = st();
  uint32_t now = timesync::now();
  if (backoff::weatherBlocked(s.weather, s.weatherHash, clockTrusted(), now) && !manualUpdate) {
    if (alreadyConnected) wifi::stop();
    ESP_LOGW(TAG, "Stock request deferred by backoff (class %u)", s.weather.failureClass);
    const uint32_t wait = weatherWaitSeconds(now);
    sleepFor(wait ? (wait > 3600 ? 3600 : wait) : 60);
  }
  if (!alreadyConnected) sampleSupply();
  const auto connection = alreadyConnected ? wifi::ConnectResult{wifi::ConnectStatus::Connected} :
      wifi::connect(cfg.wifiSsid, cfg.wifiPassword, s.wifiHint, button::cancellation());
  yieldToSetup();
  if (connection.status == wifi::ConnectStatus::Cancelled) sleepFor(0);
  if (!connection.connected()) {
    wifi::stop();
    s.forceWeather = true;
    backoff::recordNetworkFailure(s.network, clockTrusted(), timesync::now());
    if (firstRun) {
      ui::drawWifiFailed(canvas);
      showFrame(cfg.epdModel, false);
    }
    sleepUntilNetworkRetry();
  }
  const bool hadTime = clockTrusted();
  const bool ntpWanted = !hadTime || now - s.lastNtpSync >= kNtpIntervalSeconds;
  const bool ntpOk = ntpWanted && timesync::syncNtp(kNtpTimeoutMs, button::cancellation()) == operation::Result::Ok;
  yieldToSetup();
  if (ntpOk) {
    s.timeValid = true;
    s.lastNtpSync = timesync::now();
  }
  const stock::Result result = fetchStocks(cfg);
  yieldToSetup();
  if (result.cancelled) sleepFor(0);
  if (result.ok && result.serverTime && ntpWanted && !ntpOk) {
    timesync::set(result.serverTime); s.timeValid = true; s.lastNtpSync = result.serverTime;
  }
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

[[noreturn]] void weatherCycle(AppConfig& cfg, bool firstRun, bool alreadyConnected = false,
                              bool manualRecovery = false, bool manualUpdate = false) {
  button::setContext(button::Context::Updating);
  yieldToSetup();
  if (st().page == static_cast<uint8_t>(Page::Calendar)) calendarCycle(cfg, firstRun, alreadyConnected);
  if (!weatherPage()) stockCycle(cfg, firstRun, alreadyConnected, manualUpdate || manualRecovery);
  RetainedState& s = st();
  uint32_t now = timesync::now();

  const bool blocked = backoff::weatherBlocked(s.weather, s.weatherHash, clockTrusted(), now);
  const bool rateLimited = s.weather.failureClass == static_cast<uint8_t>(weather::Failure::RateLimited);
  if (blocked && !offline::retryDue(s.offline, now) && (rateLimited || !manualUpdate)) {
    if (alreadyConnected) wifi::stop();
    if (manualRecovery || firstRun) {
      if (manualRecovery) ui::drawConnectedWeatherFailed(canvas);
      else ui::drawWeatherFailed(canvas);
      showFrame(cfg.epdModel, false);
    }
    ESP_LOGW(TAG, "Weather request deferred by backoff (class %u)", s.weather.failureClass);
    if (canUpdateClock()) {
      if (!refreshClock(now)) s.forceWeather = true;
      sleepFor(secondsToNextMinute(now));
    }
    const uint32_t wait = weatherWaitSeconds(now);
    sleepFor(wait ? (wait > 3600 ? 3600 : wait) : 60);
  }

  if (!alreadyConnected) sampleSupply();
  ESP_LOGI(TAG, "Wi-Fi connect (SSID %u bytes)", unsigned(cfg.wifiSsid.size()));
  const auto connection = alreadyConnected ? wifi::ConnectResult{wifi::ConnectStatus::Connected} :
      wifi::connect(cfg.wifiSsid, cfg.wifiPassword, s.wifiHint, button::cancellation());
  yieldToSetup();
  if (connection.status == wifi::ConnectStatus::Cancelled) sleepFor(0);
  offline::recordAutomatic(s.offline, connection.status, timesync::now());
  if (!connection.connected()) {
    wifi::stop();
    s.forceWeather = true;
    if (s.offline.mode == offline::Mode::ButtonSleep) enterDormant();
    if (s.offline.mode == offline::Mode::RetryPending) {
      s.network = {};
      waitOfflineRetry(false);
      sleepFor(1);
    }
    backoff::recordNetworkFailure(s.network, clockTrusted(), timesync::now());
    if (firstRun) {
      ui::drawWifiFailed(canvas);
      showFrame(cfg.epdModel, false);
    }
    sleepUntilNetworkRetry();
  }
  // A due missing-SSID retry may probe Wi-Fi during an API rate limit, but
  // must not fetch weather. Connection success clears the offline deadline,
  // preventing an expired retry from clamping every sleep to zero.
  if (blocked && rateLimited) {
    wifi::stop();
    sleepFor(canUpdateClock() ? secondsToNextMinute(timesync::now()) : weatherWaitSeconds(timesync::now()));
  }
  const bool hadTime = clockTrusted();
  const bool ntpWanted = !hadTime || now - s.lastNtpSync >= kNtpIntervalSeconds;
  const bool ntpOk = ntpWanted && timesync::syncNtp(kNtpTimeoutMs, button::cancellation()) == operation::Result::Ok;
  yieldToSetup();
  if (ntpOk) {
    s.timeValid = true;
    s.lastNtpSync = timesync::now();
  }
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
      timesync::set(result.serverTime); s.timeValid = true; s.lastNtpSync = result.serverTime; now = result.serverTime;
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

  if (result.needsLocation && !s.portalAttempted && !manualRecovery) {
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
    showWeather(cfg, result.data);
    if (!usesDClock() || panel2in9d.hasClockFrame()) s.network = NetworkRetry{};
  } else {
    // A failed fetch with a lost 2.9D clock frame retries on the network
    // schedule (1/2/10/60 min); a missing clock was already recorded above.
    if (usesDClock() && clockTrusted()) backoff::recordNetworkFailure(s.network, true, now);
    // Keep the previous picture; only a fresh start shows the error page.
    if (manualRecovery || firstRun) {
      if (manualRecovery) ui::drawConnectedWeatherFailed(canvas);
      else ui::drawWeatherFailed(canvas);
      showFrame(cfg.epdModel, false);
    }
  }
  sleepUntilNextWake();
}

}  // namespace

extern "C" void app_main() {
#if CONFIG_WEATHER_DIAGNOSTICS
  esp_log_level_set(TAG, ESP_LOG_INFO);
#endif
  detectedModel = -1;
  supplySampled = false;
  power::begin();
  timesync::applyTimezone();
  const power::Wake wake = power::wakeReason();
  const bool retainedValid = retained::load(wake == power::Wake::DeepSleep);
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
  const bool pressed = event != button::Event::None;
  const bool explicitSetup = event == button::Event::Long;
  const bool wasDormant = s.offline.mode == offline::Mode::ButtonSleep;
  const bool manualRecovery = wasDormant && event == button::Event::Short && !s.setupRequired;
  const bool manualUpdate = event == button::Event::Short;

  // Every cold boot (power-on, reset, the boot after flashing) checks the
  // battery divider once, so the production flasher can reject a board whose
  // ADC reads clipped or nothing. Deep-sleep wakes skip it.
  if (wake != power::Wake::DeepSleep) {
    sampleSupply();
    char mv[8];
    printf("IP29_BATTERY/1 status=%s mv=%s\n", battery::verdict(supply), supplyMillivolts(mv));
    fflush(stdout);
  }

  // A release wake only rearms the input. Preserve the original timer's
  // absolute deadline; simultaneous timer/GPIO wakes still run due work.
  if (releaseWake && !pressed && !power::timerWake()) {
    if (!previousDeadline) sleepButtonOnly();
    if (previousDeadline > power::clockUs()) power::deepSleepUntil(previousDeadline);
  }
  if (wake == power::Wake::Abnormal && !pressed) faultSleep("abnormal reset");
  if ((wasDormant || s.setupRequired) && !pressed) sleepButtonOnly();
  if (manualRecovery) {
    button::setContext(button::Context::Updating);
    ui::drawReconnecting(canvas);
    showFrame(s.settingsValid ? s.model : unconfiguredModel(), false);
    yieldToSetup();
  }

  if (!pressed) waitOfflineRetry(true);
  if (!pressed && !offline::retryDue(s.offline, timesync::now()) &&
      retainedValid && s.settingsValid && clockTrusted()) minuteWake();

  // Weather, recovery or portal: needs the filesystem and configuration.
  const bool fsOk = mountFilesystem();
  if (!fsOk) {
    if (wasDormant) enterDormant();  // return to the existing button sleep
    s.offline = {};  // filesystem faults do not count as an absent saved SSID
    faultSleep("filesystem unavailable");  // never format or discard credentials
  }
  AppConfig cfg;
  if (factory::run(kFsRoot, {factoryBegin, factoryDisplay, factoryEvent, factorySleep,
                           factory::consumeMarker, factory::armMarker}, pressed)) factorySleep();
  // Factory resource validation uses a short watchdog; restore the normal
  // dispatcher budget after successful first-use activation.
  armWakeBudget(kWakeBudgetMs);
  bool haveConfig = fsOk && config::load(kFsRoot, cfg);
  if (haveConfig) {
    ESP_LOGI(TAG, "config: model=%s showtime=%u interval=%umin hours=%u-%u city=%s ssid=%u bytes", cfg.epdType.c_str(),
             cfg.showTime, cfg.sleepMinutes, cfg.startHour, cfg.endHour, cfg.city.c_str(),
             unsigned(cfg.wifiSsid.size()));
    adoptSettings(cfg);
    // A short press shows the next page (a single page just refreshes).
    if (manualUpdate && !manualRecovery && !wasDormant && !s.setupRequired) advancePage(cfg);
  } else {
    ESP_LOGW(TAG, "no valid /config.json");
  }
  bool firstRun = !retainedValid;

  if (manualRecovery && haveConfig) {
    if (haveConfig) {
      const auto connection = wifi::connect(cfg.wifiSsid, cfg.wifiPassword, s.wifiHint, button::cancellation());
      yieldToSetup();
      if (connection.status == wifi::ConnectStatus::Cancelled) sleepFor(0);
      if (offline::afterManualConnection(connection.status) == offline::ManualAction::FetchWeather) {
        s.offline = {};
        s.network = {};
        s.forceWeather = true;
        weatherCycle(cfg, true, true, true, true);
      }
      wifi::stop();
    }
    // The portal validates the draft network/weather before its explicit Save;
    // failed validation stays in this same bounded, user-operated window.
    if (setup(cfg, haveConfig, true)) sleepUntilNextWake();
    enterDormant();
  }

  if (explicitSetup || s.setupRequired || !haveConfig || !cfg.weatherReady()) {
    if (setup(cfg, haveConfig)) sleepUntilNextWake();
    if (!haveConfig || !cfg.weatherReady()) {
      s.portalAttempted = true;
      s.setupRequired = true;
      ui::drawPortalEnded(canvas);
      showFrame(haveConfig ? cfg.epdModel : unconfiguredModel(), false);
      sleepButtonOnly();
    }
    if (wasDormant) enterDormant();
    firstRun = true;
    s.forceWeather = true;
    s.offline = {};
    armWakeBudget(kWakeBudgetMs);
  }
  weatherCycle(cfg, firstRun, false, false, manualUpdate || explicitSetup);
}
