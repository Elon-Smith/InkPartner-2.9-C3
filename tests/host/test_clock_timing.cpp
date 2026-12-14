// Real app_main with fakes whose network fetch and full refresh consume time
// (audit finding F14). Field case on Board1, 2026-11-11: a short press at
// 09:45:51 drew "09:45"; the refresh ended after 09:46:00 and the panel kept
// "09:45" for the whole of 09:46 because the next wake was 09:47:01.
#include "check.h"
#include "ui/frame_cache.h"
#include "board/faultlog.h"
#include "board/battery.h"
#include "board/button.h"
#include "board/power.h"
#include "board/retained.h"
#include "config/app_config.h"
#include "epd/panel.h"
#include "esp_littlefs.h"
#include "net/time_sync.h"
#include "net/https.h"
#include "portal/portal.h"
#include "ui/layout.h"
#include "ui/pages.h"
#include "ui/power_screens.h"
#include "weather/weather.h"
#include <stdexcept>
#include <string>
extern "C" void app_main();

namespace tfake {
constexpr uint32_t epoch = 1700006400;  // fake local midnight
struct Sleep { uint32_t seconds; bool button; };
RetainedState state;
AppConfig cfg;
uint32_t now;
button::Event input;
bool gpio;
uint32_t fetchSeconds, refreshSeconds;
uint32_t newsSeconds;
bool ntpSuccess;
std::string drawn;  // digits passed to the weather layout or the minute update
void init(uint32_t at) {
  state = {}; cfg = {}; now = at; input = button::Event::None; gpio = false; drawn.clear();
  fetchSeconds = 4; refreshSeconds = 4;
  newsSeconds = 0;
  ntpSuccess = true;
  state.settingsValid = state.timeValid = state.clockFrameReady = true;
  state.model = 10; state.showTime = 1; state.endHour = 24; state.sleepMinutes = 60;
  state.lastNtpSync = at; state.nextWeather = at + 1800;
  cfg.wifiSsid = "saved"; cfg.wifiPassword = "password"; cfg.locationId = "101010100";
  cfg.locationAuto = false; cfg.locationName = "test"; cfg.showTime = 1; cfg.epdModel = 10;
  epd::mockClockFrame = true; epd::mockPanelTimeout = false;
}
Sleep run() { try { app_main(); } catch (Sleep s) { return s; } throw std::runtime_error("app returned"); }
int minuteOf(uint32_t t) { return static_cast<int>((t - epoch) % 86400 / 60); }
}  // namespace tfake

namespace retained {
RetainedState& state() { return tfake::state; }
bool load(bool) { return true; }
void save() {}
}
namespace button {
void begin(bool, const Retained&) {}
void setContext(Context) {}
Event peek() { return tfake::input; }
Event take() { auto e = tfake::input; tfake::input = Event::None; return e; }
Event settle() { return take(); }
void setQueueShorts(bool) {}
uint8_t takeQueued() { return 0; }
static bool cancelled(void*) { return false; }
operation::Cancel cancellation() { return {cancelled, nullptr}; }
}
namespace power {
[[noreturn]] void deepSleepShipping() { throw tfake::Sleep{0, true}; }
void begin() {}
Wake wakeReason() { return Wake::DeepSleep; }
WakeSource wakeSource() { return tfake::gpio ? WakeSource::Button : WakeSource::Timer; }
bool buttonWake() { return tfake::gpio; }
bool timerWake() { return !tfake::gpio; }
int64_t clockUs() { return static_cast<int64_t>(tfake::now) * 1000000; }
const char* resetReasonName() { return "fake"; }
bool resetWasWatchdog() { return false; }
void armWatchdog(uint32_t, void (*)()) {}
bool lightSleep(uint32_t, int, bool) { return true; }
[[noreturn]] void deepSleep(uint32_t seconds) { throw tfake::Sleep{seconds, false}; }
[[noreturn]] void deepSleepUntil(int64_t until) { deepSleep(static_cast<uint32_t>((until - clockUs()) / 1000000)); }
[[noreturn]] void deepSleepButton() { throw tfake::Sleep{0, true}; }
}
namespace config {
bool load(const char*, AppConfig& c) { c = tfake::cfg; return true; }
bool save(const char*, const AppConfig&) { return true; }
}
bool AppConfig::weatherReady() const { return true; }
uint32_t AppConfig::weatherHash() const { return 1; }
namespace wifi {
ConnectResult connect(const std::string&, const std::string&, WifiHint&, operation::Cancel) { return {ConnectStatus::Connected}; }
void stop() {}
bool running() { return false; }
std::string hotspotName() { return "EPD29-TEST"; }
}
namespace timesync {
void applyTimezone() {}
uint32_t now() { return tfake::now; }
void set(uint32_t t) { tfake::now = t; }
int64_t nowUs() { return static_cast<int64_t>(tfake::now) * 1000000; }
void shiftUs(int64_t) {}
int64_t lastStepUs() { return 0; }
operation::Result syncNtp(uint32_t, operation::Cancel) { return tfake::ntpSuccess ? operation::Result::Ok : operation::Result::Failed; }
LocalTime local(uint32_t t) { uint32_t d = (t - tfake::epoch) % 86400; return {int(d / 3600), int(d % 3600 / 60), int(d % 60)}; }
}
namespace weather {
Result fetch(const AppConfig& c, uint32_t, uint32_t, operation::Cancel) {
  tfake::now += tfake::fetchSeconds;  // Wi-Fi + DNS + TLS + response
  Result r; r.ok = true; r.failure = Failure::None; r.location = {c.locationId, c.locationName};
  r.serverTime = tfake::now; return r;
}
}
namespace portal {
Exit run(AppConfig&, bool, const char*, uint32_t, Complete, Ready, operation::Cancel) { return Exit::Timeout; }
}
HttpResponse httpsNewsGet(uint32_t budget, const HttpStream&, operation::Cancel) {
  CHECK(budget == 4000); tfake::now += tfake::newsSeconds; return {};
}
namespace ui {
bool messageFits(const epd::Canvas&, bool, const std::string&) { return true; }
void drawClockDigits(epd::Canvas&, const char* d) { tfake::drawn.assign(d, 4); }
void clearClockArea(epd::Canvas&) {}
void drawWeatherWithClock(epd::Canvas&, const WeatherData&, const char* d) {
  tfake::drawn.assign(d, 4);
  tfake::now += tfake::refreshSeconds;  // full refresh (3.6 s on Board1) follows the draw
}
void drawWeatherOnly(epd::Canvas&, const WeatherData&) {}
void drawWeatherFailed(epd::Canvas&) {}
void drawWifiFailed(epd::Canvas&) {}
bool drawPortal(epd::Canvas&, const std::string&) { return true; }
void drawPortalEnded(epd::Canvas&) {}
void drawLowBattery(epd::Canvas&) {}
void drawStorageFault(epd::Canvas&) {}
void drawBatteryIcon(epd::Canvas&, uint8_t) {}
}
namespace ui {
void drawCalendar(epd::Canvas&, const cal::Date&) {}
bool drawFeaturePage(epd::Canvas&, uint8_t page, const AppConfig&, uint32_t, const uint8_t*) { return page >= 4 && page <= 7; }
void drawStockChart(epd::Canvas&, const stock::Quote&, const stock::Series&, uint32_t) {}
void drawStockList(epd::Canvas&, const std::vector<stock::Quote>&, const std::vector<stock::Series>&, uint32_t) {}
void drawStockFailed(epd::Canvas&) {}
}
namespace stock {
Result fetch(const std::vector<std::string>&, size_t, uint32_t, operation::Cancel) { return {}; }
}
namespace faultlog {
void record(health::Fault, uint32_t, uint16_t) {}
void print() {}
bool injectOnce(uint8_t) { return false; }
}
namespace frame_cache {
bool save(const char*, uint8_t, uint32_t, uint32_t, uint32_t, const uint8_t*, size_t) { return true; }
bool load(const char*, uint8_t, uint32_t, uint32_t, uint8_t*, size_t, uint32_t&) { return false; }
}
namespace battery { Reading sample() { return {true, 3900, false}; } }
int esp_vfs_littlefs_register(const esp_vfs_littlefs_conf_t*) { return 0; }
int esp_littlefs_info(const char*, size_t* t, size_t* u) { *t = *u = 0; return 0; }
int64_t esp_timer_get_time() { return static_cast<int64_t>(tfake::now) * 1000000; }
void vTaskDelay(unsigned) {}

// Short press at second `pressSecond` of 09:34; fetch 4 s, refresh 4 s.
static void pressAt(int pressSecond, std::string& shown, int& staleSeconds, uint32_t& sleepSeconds) {
  using namespace tfake;
  init(epoch + 9 * 3600 + 34 * 60 + static_cast<uint32_t>(pressSecond));
  input = button::Event::Short; gpio = true;
  const auto sleep = run();
  shown = drawn; sleepSeconds = sleep.seconds;
  const int shownMinute = (shown[0] - '0') * 600 + (shown[1] - '0') * 60 + (shown[2] - '0') * 10 + (shown[3] - '0');
  // Seconds after the press-cycle ends during which the panel shows a minute
  // that is no longer current (until the next wake refreshes it).
  staleSeconds = 0;
  for (uint32_t t = now; t < now + sleep.seconds; ++t) if (minuteOf(t) != shownMinute) ++staleSeconds;
  std::printf("  press 09:34:%02d -> drew %s, cycle ends 09:%02d:%02d, sleeps %us, stale %ds\n", pressSecond,
              shown.c_str(), minuteOf(now) % 60, int((now - epoch) % 60), sleepSeconds, staleSeconds);
}

TEST(clock_refresh_crossing_minute_is_corrected_immediately) {
  std::string shown; int stale = 0; uint32_t sleep = 0;
  pressAt(10, shown, stale, sleep);
  CHECK(shown == "0934" && stale <= 2 && sleep == 43);  // unchanged: next wake 09:35:01
  pressAt(57, shown, stale, sleep);
  CHECK(shown == "0935" && stale <= 2);                 // drawn after the boundary
  pressAt(51, shown, stale, sleep);                     // field case: ends 09:34:59
  CHECK(shown == "0934" && stale <= 2);
  pressAt(53, shown, stale, sleep);                     // ends 09:35:01 with "0934" on the panel
  CHECK(shown == "0934" && sleep == 1 && stale <= 2);
  // The 1 s handoff wake is an ordinary minute wake: it draws the current
  // minute and then sleeps to the next minute's second 1.
  tfake::now += sleep;
  tfake::gpio = false;
  const auto next = tfake::run();
  CHECK(tfake::drawn == "0935");
  CHECK(next.seconds + tfake::now == tfake::epoch + 9 * 3600 + 36 * 60 + 1);
}

TEST(clock_news_budget_crossing_minute_is_corrected) {
  using namespace tfake;
  init(epoch + 9 * 3600 + 34 * 60 + 49);
  input = button::Event::Short; gpio = true; newsSeconds = 4;
  const auto sleep = run();
  CHECK(drawn == "0934"); CHECK(sleep.seconds == 1);  // ends at 09:35:01
  now += sleep.seconds; gpio = false; run(); CHECK(drawn == "0935");
}

TEST(clock_http_date_fallback_does_not_lose_news_download_time) {
  using namespace tfake;
  init(epoch + 9 * 3600 + 34 * 60 + 54);
  input = button::Event::Short; gpio = true; newsSeconds = 4; ntpSuccess = false; state.lastNtpSync = 0;
  run(); CHECK(drawn == "0935"); CHECK(now == epoch + 9 * 3600 + 35 * 60 + 6);
}
