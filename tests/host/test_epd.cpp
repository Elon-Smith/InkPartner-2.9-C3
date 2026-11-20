// Panel protocols against the byte streams recorded from the original driver
// (tests/golden/trace-*.txt), plus 2.9D retained-frame and fault behavior.
#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

#include "check.h"
#include "epd/canvas.h"
#include "epd/panel.h"
#include "mock_bus.h"
#include "ui/layout.h"

namespace {

std::map<std::string, std::string> loadGolden(const std::string& file) {
  std::ifstream in(check::path(file));
  std::map<std::string, std::string> steps;
  std::string line, current;
  while (std::getline(in, line)) {
    if (line.rfind("# ", 0) == 0) current = line.substr(2);
    else steps[current] += line + "\n";
  }
  return steps;
}

void fill(uint8_t* frame, int seed) {
  for (int y = 0; y < 296; ++y)
    for (int b = 0; b < 16; ++b) frame[y * 16 + b] = uint8_t(y * 17 + b * 29 + (y >> 8) + seed);
}

// The scripted sequence used to record the golden traces.
void checkAgainstGolden(epd::Panel& first, epd::Panel& second, MockBus& bus, const char* file) {
  const auto golden = loadGolden(file);
  CHECK(!golden.empty());
  uint8_t frame[epd::kFrameBytes];
  auto step = [&](const char* name) {
    const std::string actual = bus.dump();
    const auto it = golden.find(name);
    std::string expected = it != golden.end() ? it->second : "";
    // Keep the historical captures immutable. The only intentional protocol
    // delta is the 2.9D four-frame power-off setting immediately before POF.
    if (first.model() == epd::Model::Epd2in9d &&
        (std::string(name) == "deepsleep" || std::string(name) == "deepsleep_after_timed")) {
      const auto off = expected.find("C 02\n");
      CHECK(off != std::string::npos);
      if (off != std::string::npos) expected.insert(off, "C 03 30\n");
    }
    CHECK(it != golden.end() && expected == actual);
    if (it != golden.end() && expected != actual)
      std::fprintf(stderr, "  step %s differs\n--- expected\n%s--- actual\n%s", name, expected.c_str(),
                   actual.c_str());
    bus.trace.clear();
  };
  fill(frame, 0);
  first.initFull();
  step("init_full");
  first.displayFull(frame);
  step("dis_full");
  first.sleep();
  step("deepsleep");
  second.initPartial();
  step("init_part");
  fill(frame, 7);
  second.displayPartial(24, 95, 128, 295, frame);
  step("dis_part");
  second.sleep();
  step("deepsleep_after_timed");
}

std::vector<uint8_t> goldenFrame(const char* name) {
  std::ifstream in(check::path(std::string("tests/golden/frames/") + name), std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

}  // namespace

TEST(epd_2in9d_matches_original_byte_stream) {
  MockBus bus;
  bus.busy = true;  // 2.9D: high = ready
  epd::Epd2in9dPanel a(bus), b(bus);
  a.invalidateCache();
  checkAgainstGolden(a, b, bus, "tests/golden/trace-2in9d.txt");
}

TEST(epd_wx29_matches_original_byte_stream) {
  MockBus bus;
  bus.busy = false;  // WX29: low = ready
  epd::Wx29Panel a(bus), b(bus);
  checkAgainstGolden(a, b, bus, "tests/golden/trace-wx29.txt");
}

TEST(epd_detect_recognises_a01_only_on_ssd16xx_busy_pulse) {
  // 2.9D: BUSY reads idle (high) after GET_STATUS; nothing else is sent.
  MockBus d;
  d.busy = true;
  CHECK(epd::detectModel(d) == epd::Model::Epd2in9d);
  CHECK(d.dump() == "C 71\n");
  CHECK(d.resets == 1);

  // A01 as measured on Board1: idle low, BUSY high for ~73 ms after 0x22/0x20.
  MockBus a;
  uint32_t enabledAt = 0;
  a.busyScript = [&](uint32_t t) {
    if (!enabledAt && a.find(0x20)) enabledAt = t;
    return enabledAt && t - enabledAt < 73;
  };
  CHECK(epd::detectModel(a) == epd::Model::Wx29);
  CHECK(a.dump() == "C 71\nC 22 c0\nC 20\n");
  CHECK(a.clock < 200);

  // Idle low without any reaction (missing panel, floating BUSY): old default.
  MockBus none;
  none.busy = false;
  CHECK(epd::detectModel(none) == epd::Model::Epd2in9d);
  CHECK(none.clock < 100);

  // BUSY that rises but never completes a pulse within the bound: old default.
  MockBus stuck;
  stuck.busyScript = [&](uint32_t) { return stuck.find(0x20) != nullptr; };
  CHECK(epd::detectModel(stuck) == epd::Model::Epd2in9d);
  CHECK(stuck.clock < 600);
}

static void checkMinuteUpdatesForDay(bool defaultPower) {
  MockBus bus;
  epd::Epd2in9dPanel panel(bus, epd::Epd2in9dPanel::IdleMode::PowerOffStandby);
  epd::Canvas canvas(check::path("assets/fs").c_str());
  const auto weather = goldenFrame("model10-state1.bin");  // weather frame showing 12:34
  CHECK(weather.size() == epd::kFrameBytes);
  memcpy(canvas.buffer(), weather.data(), epd::kFrameBytes);
  panel.initFull();
  panel.displayFull(canvas.buffer());
  CHECK(panel.confirmClockFrame());
  CHECK(panel.sleep());
  CHECK(panel.hasClockFrame());

  int full = 0, partial = 0;
  epd::Canvas expected(check::path("assets/fs").c_str());
  for (int minute = 1; minute <= 1440; ++minute) {
    const int t = (12 * 60 + 34 + minute) % 1440;
    const char digits[4] = {char('0' + t / 600), char('0' + t / 60 % 10), char('0' + t % 60 / 10),
                            char('0' + t % 10)};
    using Refresh = epd::Epd2in9dPanel::ClockRefresh;
    const Refresh mode = panel.prepareClockFrame(canvas.buffer());
    CHECK(mode != Refresh::Recover);
    ui::clearClockArea(canvas);
    ui::drawClockDigits(canvas, digits);
    bus.trace.clear();
    if (mode == Refresh::Full) {
      ++full;
      panel.initFull();
      panel.displayFull(canvas.buffer());
      CHECK(panel.confirmClockFrame());
    } else {
      ++partial;
      if (defaultPower) panel.initPartial(epd::Epd2in9dPanel::PartialDrive::ControllerDefault);
      else panel.initPartial();
      // Both controller planes are restored before the window transfer.
      const auto* old = bus.find(0x10);
      CHECK(old && old->data.size() == epd::kFrameBytes);
      if (defaultPower) {
        const auto* setting = bus.find(0x00);
        CHECK(setting && setting->data == std::vector<uint8_t>{0xbf});
        CHECK(!bus.find(0x01) && !bus.find(0x82));
        CHECK(bus.find(0x20) && bus.find(0x21) && bus.find(0x22) && bus.find(0x23) && bus.find(0x24));
        const auto* pll = bus.find(0x30);
        CHECK(pll && pll->data == std::vector<uint8_t>{0x3a});
      }
      panel.displayPartial(0, 127, 0, 295, canvas.buffer());
      CHECK(bus.find(0x91) && bus.find(0x12));
    }
    CHECK(!panel.timedOut() && panel.hasClockFrame());
    CHECK(panel.sleep());
    // Retained frame: weather pixels unchanged, clock shows the new minute.
    memcpy(expected.buffer(), weather.data(), epd::kFrameBytes);
    ui::clearClockArea(expected);
    ui::drawClockDigits(expected, digits);
    uint8_t retained[epd::kFrameBytes];
    panel.prepareClockFrame(retained);
    CHECK(memcmp(retained, expected.buffer(), epd::kFrameBytes) == 0);
  }
  CHECK(full == 48);
  CHECK(partial == 1392);
}

TEST(epd_2in9d_minute_updates_for_a_day) { checkMinuteUpdatesForDay(false); }
TEST(epd_2in9d_default_power_minutes_for_a_day) { checkMinuteUpdatesForDay(true); }

TEST(epd_2in9d_stuck_busy_is_bounded) {
  MockBus bus;
  epd::Epd2in9dPanel panel(bus);
  uint8_t frame[epd::kFrameBytes];
  fill(frame, 3);
  bus.busy = true;
  panel.initFull();
  panel.displayFull(frame);
  CHECK(panel.confirmClockFrame());
  bus.busy = false;  // controller never signals ready
  bus.trace.clear();
  uint32_t started = bus.clock;
  panel.initFull();
  CHECK(panel.timedOut());
  CHECK(bus.clock - started < 8200);
  CHECK(!panel.hasClockFrame());  // a fault invalidates the retained frame
  started = bus.clock;
  CHECK(!panel.sleep());
  CHECK(bus.clock - started < 2700);
  CHECK(bus.find(0x02) && bus.find(0x07));  // power-off and sleep still sent
  CHECK(bus.resets > 0);                    // reset before the shutdown attempt
  CHECK(panel.prepareClockFrame(frame) == epd::Epd2in9dPanel::ClockRefresh::Recover);
}

TEST(epd_2in9d_late_busy_after_power_off) {
  // BUSY can still read ready right after POWER_OFF and only drop later; the
  // deep-sleep command must wait for the real completion.
  for (uint32_t delay : {1u, 30u}) {
    MockBus bus;
    epd::Epd2in9dPanel panel(bus);
    bus.busyScript = [&bus, delay](uint32_t now) {
      const Transfer* off = bus.find(0x02);
      if (!off) return true;
      const uint32_t elapsed = now - off->at;
      return !(elapsed >= delay && elapsed < 80);
    };
    CHECK(panel.sleep());
    CHECK(bus.find(0x07)->at >= bus.find(0x02)->at + 100);
  }
}

TEST(epd_2in9d_four_frame_power_off_after_full_partial_and_fault) {
  // Model the documented PFS-controlled shutdown duration, not a fixed
  // artificial BUSY pulse. Every shutdown (including after fault reset) must
  // select four frames before POF, wait for completion, and retain the image.
  // This verifies the protocol; it cannot model the real panel's discharge.
  for (int scenario = 0; scenario < 3; ++scenario) {
    MockBus bus;
    epd::Epd2in9dPanel panel(bus);
    uint8_t frame[epd::kFrameBytes];
    fill(frame, 11);
    panel.initFull();
    panel.displayFull(frame);
    CHECK(panel.confirmClockFrame());
    if (scenario == 1) {
      CHECK(panel.sleep());
      panel.initPartial();
      panel.displayPartial(0, 127, 0, 295, frame);
    } else if (scenario == 2) {
      bus.busy = false;
      panel.initFull();
      CHECK(panel.timedOut());
    }
    const int resetsBeforeSleep = bus.resets;
    bus.trace.clear();
    bus.busyScript = [&bus](uint32_t now) {
      const auto* off = bus.find(0x02);
      if (!off) return true;
      const auto* pfs = bus.find(0x03);
      const unsigned frames = pfs && pfs->data.size() == 1 ? 1 + ((pfs->data[0] >> 4) & 3) : 1;
      return now - off->at >= frames * 10;  // 100 Hz, per the reference specification
    };
    CHECK(panel.sleep() == (scenario != 2));
    const auto* pfs = bus.find(0x03);
    const auto* off = bus.find(0x02);
    const auto* sleep = bus.find(0x07);
    CHECK(pfs && off && sleep);
    if (pfs && off && sleep) {
      CHECK(pfs->data == std::vector<uint8_t>{0x30});
      CHECK(pfs < off && off < sleep);
      CHECK(sleep->data == std::vector<uint8_t>{0xa5});
      CHECK(sleep->at >= off->at + 40 + 20);  // four frames + ready qualification
      CHECK(bus.clock >= sleep->at + 10);     // sleep entry before SPI is parked
    }
    CHECK(bus.resets == resetsBeforeSleep + (scenario == 2 ? 1 : 0));
    CHECK(panel.hasClockFrame() == (scenario != 2));
    if (scenario != 2) {
      uint8_t retained[epd::kFrameBytes];
      panel.prepareClockFrame(retained);
      CHECK(memcmp(retained, frame, epd::kFrameBytes) == 0);
    }
  }
}

TEST(epd_2in9d_partial_refused_without_retained_frame) {
  MockBus bus;
  epd::Epd2in9dPanel panel(bus);
  panel.invalidateCache();
  panel.initPartial();
  CHECK(bus.trace.empty());  // no reset/power-on for an unsafe partial update
  uint8_t frame[epd::kFrameBytes] = {};
  panel.displayPartial(0, 127, 0, 295, frame);
  CHECK(!bus.find(0x12));
}

TEST(epd_2in9d_power_off_standby_and_fault_fallback) {
  MockBus bus;
  epd::Epd2in9dPanel panel(bus, epd::Epd2in9dPanel::IdleMode::PowerOffStandby);
  uint8_t frame[epd::kFrameBytes];
  fill(frame, 12);
  panel.initFull();
  panel.displayFull(frame);
  CHECK(panel.confirmClockFrame());
  const int resetsBeforeSleep = bus.resets;
  bus.trace.clear();
  CHECK(panel.sleep());
  CHECK(bus.find(0x03) && bus.find(0x02));
  CHECK(!bus.find(0x07));
  CHECK(bus.resets == resetsBeforeSleep);
  CHECK(panel.hasClockFrame());

  // Standby must still wait for the analogue power-off, not simply omit
  // deep sleep and leave immediately. A stuck POF invalidates the cache
  // and uses the original deep-sleep fallback with a bounded wait.
  bus.trace.clear();
  bus.busyScript = [&bus](uint32_t) { return bus.find(0x02) == nullptr; };
  const uint32_t started = bus.clock;
  CHECK(!panel.sleep());
  CHECK(bus.clock - started >= 2000 && bus.clock - started < 2100);
  CHECK(bus.find(0x07));
  CHECK(!panel.hasClockFrame());
}

namespace {

// Bus that sleeps until BUSY reads the requested level (1 ms resolution),
// like the Board1 light-sleep hook; fixed delays stay exact.
class SleepingBus : public MockBus {
public:
  int waits = 0;
  uint32_t longestSlice = 0;
  bool allReady = true;
  void waitBusy(bool level, uint32_t maxMs) override {
    ++waits;
    longestSlice = std::max(longestSlice, maxMs);
    allReady = allReady && level;
    for (uint32_t t = 0; t < maxMs && busyHigh() != level; ++t) ++clock;
  }
};

// BUSY low for a fixed time after power-on, refresh and power-off commands.
void scriptBusy(MockBus& bus) {
  bus.busyScript = [&bus](uint32_t now) {
    for (auto it = bus.trace.rbegin(); it != bus.trace.rend(); ++it) {
      const uint32_t hold = it->command == 0x04 ? 30 : it->command == 0x12 ? 300 : it->command == 0x02 ? 50 : 0;
      if (hold) return now - it->at >= hold;
    }
    return true;
  };
}

// Full refresh, standby, default-power partial refresh, standby.
std::string runWithoutPolls(MockBus& bus, uint32_t& refreshToNext) {
  epd::Epd2in9dPanel panel(bus, epd::Epd2in9dPanel::IdleMode::PowerOffStandby);
  panel.invalidateCache();
  uint8_t frame[epd::kFrameBytes];
  fill(frame, 5);
  scriptBusy(bus);
  panel.initFull();
  panel.displayFull(frame);
  CHECK(panel.confirmClockFrame());
  CHECK(panel.sleep());
  fill(frame, 6);
  panel.initPartial(epd::Epd2in9dPanel::PartialDrive::ControllerDefault);
  panel.displayPartial(0, epd::kWidth - 1, 0, epd::kHeight - 1, frame);
  CHECK(!panel.timedOut() && panel.hasClockFrame());
  CHECK(panel.sleep());
  std::string out;
  refreshToNext = UINT32_MAX;
  for (size_t i = 0; i < bus.trace.size(); ++i) {
    if (bus.trace[i].command == 0x71) continue;
    out += std::to_string(bus.trace[i].command) + ":" + std::to_string(bus.trace[i].data.size()) + ";";
    if (bus.trace[i].command != 0x12) continue;
    for (size_t j = i + 1; j < bus.trace.size(); ++j)
      if (bus.trace[j].command != 0x71) {
        refreshToNext = std::min(refreshToNext, bus.trace[j].at - bus.trace[i].at);
        break;
      }
  }
  return out;
}

}  // namespace

TEST(epd_2in9d_sleeping_busy_wait_keeps_protocol_and_timing) {
  MockBus polling;
  SleepingBus sleeping;
  uint32_t pollingGap = 0, sleepingGap = 0;
  const std::string a = runWithoutPolls(polling, pollingGap);
  const std::string b = runWithoutPolls(sleeping, sleepingGap);
  CHECK(!a.empty() && a == b);  // same commands and payload sizes, only fewer GET_STATUS polls
  CHECK(sleeping.waits > 0 && sleeping.allReady && sleeping.longestSlice == 20);
  auto polls = [](const MockBus& bus) {
    return std::count_if(bus.trace.begin(), bus.trace.end(), [](const Transfer& t) { return t.command == 0x71; });
  };
  CHECK(polls(sleeping) * 5 < polls(polling));
  // Refresh is never cut short: 300 ms BUSY plus the 20 ms ready re-check.
  CHECK(pollingGap >= 320 && sleepingGap >= 320 && sleepingGap <= pollingGap + 20);
}

TEST(epd_2in9d_sleeping_busy_wait_stuck_busy_is_bounded) {
  SleepingBus bus;
  epd::Epd2in9dPanel panel(bus);
  bus.busy = false;  // controller never signals ready
  uint32_t started = bus.clock;
  panel.initFull();
  CHECK(panel.timedOut());
  CHECK(bus.clock - started >= 8000 && bus.clock - started < 8200);
  started = bus.clock;
  CHECK(!panel.sleep());
  CHECK(bus.clock - started < 2700);
  CHECK(bus.find(0x02) && bus.find(0x07));
}
